//===== Copyright © 1996-2005, Valve Corporation, All rights reserved. ======//
//
// Purpose: Contains the implementation of Lua for scripting.
//
//===========================================================================//

#include "cbase.h"
#include "filesystem.h"
// HL2SB (sbrust): wall-clock for the hl2sb_lua.log entry timestamps.
#include <time.h>

// HL2SB: the Lua panic handler wants a message box and a hard exit, but pulling
// in <windows.h> here drags in min/max and the window-message macros, which
// break the engine headers included below.  Declare the two entry points
// directly instead.
#ifdef _WIN32
extern "C" __declspec( dllimport ) int __stdcall MessageBoxA( void *hWnd, const char *lpText, const char *lpCaption, unsigned int uType );
extern "C" void __cdecl _exit( int nCode );
extern "C" void __cdecl abort( void );
// Linker-provided base address of this module; lets the panic handler print
// stack addresses as RVAs (symbolizable with the deployed PDB) without pulling
// in <windows.h>, which breaks the engine headers included below.
extern "C" unsigned char __ImageBase;
extern "C" __declspec( dllimport ) unsigned short __stdcall
	RtlCaptureStackBackTrace( unsigned long FramesToSkip, unsigned long FramesToCapture,
	                          void **BackTrace, unsigned long *BackTraceHash );
#define HL2SB_MB_OK         0x00000000u
#define HL2SB_MB_ICONERROR  0x00000010u
#endif
#ifndef CLIENT_DLL
#include "gameinterface.h"
#endif
#include "steam/isteamfriends.h"
#ifdef CLIENT_DLL
#include "steam/steam_api.h"
#include "networkstringtable_clientdll.h"
#include "inetchannelinfo.h"
#include "../../../engine/lua_filesync_hash.h"
#endif
#include "networkstringtabledefs.h"
#ifndef CLIENT_DLL
#include "basescriptedtrigger.h"
// HL2SB GMod compat: ENT.Type = "nextbot" (game/server/lua/luanextbot.h).  Server
// only - the client half of a nextbot is C_NextBotCombatCharacter, which DP_NextBot
// pairs with the server's NextBotCombatCharacter.
#include "luanextbot.h"
#endif
#include "basescripted.h"
#include "weapon_hl2mpbase_scriptedweapon.h"
#include "ammodef.h"
#ifdef CLIENT_DLL
#include "../../client/lua/lgmodaudio.h"
#endif
#include "luamanager.h"
#include "lua_prepare.h"
#include "hl2sb_lua_errors.h"
#include "../../../lua/luajit/src/hl2sb/hl2sb_lua_error_report.h"
#include "mountaddons.h"

// HL2SB: defined in mountaddons.cpp but deliberately kept out of its header --
// a local declaration here keeps this a .cpp-only change (AGENTS.md §2: editing
// a .h triggers a full tree rebuild).
bool HL2SB_IsAddonDisabled( const char *pszAddonName );
bool HL2SB_IsDisabledWorkshopAddonPath( const char *path );

// HL2SB (sbrust): GMod 式第三方二进制模块加载（lua/bin/gm{sv,cl}_*_*.dll，
// gmod13_open/gmod13_close 入口）。实现在 lua_shared.dll（lua/luajit/src/hl2sb/hl2sb_binmod.c）。
// 调用点：luasrc_setmodulepaths 末尾装 searcher；两个 lua_close 之前跑 close。
// 只写 extern "C" 不写 LUA_API：非 Windows 的 LUA_API 展开是 extern，
// "extern "C" extern" 被 gcc 拒收（invalid use of 'extern' in linkage
// specification），MSVC 容忍所以 Windows 先过了。
extern "C" void HL2SB_InstallBinaryModuleSearcher( lua_State *L, const char *pszGameDir );
extern "C" void HL2SB_RunBinaryModuleCloses( lua_State *L );
#ifndef _WIN32
extern "C" void HL2SB_InstallBinaryModuleQuery( lua_State *L );
#endif
// HL2SB (sbrust): lua_shared 的 GMod 形状数据导出（g_pFullFileSystem / cvar）
// 由这里在状态初始化时灌入真指针；同前，裸 extern "C" 不带 LUA_API。
extern "C" void HL2SB_InitializeEngineInterfaces( void *pFileSystem, void *pCvar );
// GMod 的错误报告器（lua_shared 导出）：非字符串错误对象转成
// "<type> was given as Lua error!"，作为 msgh 的第一步（见 luasrc_traceback）。
extern "C" int AdvancedLuaErrorReporter( lua_State *L );

static bool luasrc_PathInDisabledAddon (const char *fullpath);
#include "luasrclib.h"
#include "luacachefile.h"
#include "tier1/lconvar.h"
#include "tier0/icommandline.h"
#include "tier0/threadtools.h"
#include "engine/ihl2sbframeprofile.h"
#include "licvar.h"
#include "lgameevents.h"
#include "activitylist.h"
#include "lsql.h"
// HL2SB: the scripted control factories (luaopen_vgui_Panel/Frame/Button) that
// luasrc_init_gameui opens for the main menu state.
#include "lua/vgui_controls/lControls.h"
// HL2SB (2026-09-21): engine timer registry shutdown (game/shared/lua/ltimer.cpp).
// Local prototype on purpose -- luasrclib.h touch would force a full rebuild.
LUA_API void HL2SB_TimerShutdown( void );
LUA_API void HL2SB_TimerResetForNewState( lua_State *pL );

// HL2SB (2026-09-21): the process-wide Lua error collector feeding the main-menu
// error viewer (lua/gameui/luaerrorsdialog.lua).  Local prototypes on purpose --
// same rule as above, no header churn.
void HL2SB_LuaRegisterErrorCollector( lua_State *L );
// Defined further down; declared here because HL2SB_LuaReportError (the Lua-side
// report path) dispatches through it before its definition.
static void HL2SB_PushTracebackHandler( lua_State *state );

int HL2SB_CallLuaChunk( lua_State *state, int results )
{
	HL2SB_PushTracebackHandler( state );
	lua_insert( state, -2 );
	const int handler = lua_gettop( state ) - 1;
	const int status = lua_pcall( state, 0, results, handler );
	lua_remove( state, handler );
	return status;
}

// HL2SB: the collector's copy-to-clipboard binding uses the same vgui ISystem
// accessors as lsystem.cpp's system.SetClipboardText (which links in BOTH dlls,
// so referencing it here is safe for the server twin too).
#include <vgui_controls/Controls.h>
#include <vgui/ISystem.h>
#ifdef CLIENT_DLL
#include <vgui_controls/Panel.h>
#include <vgui/ISurface.h>
#include "inputsystem/ButtonCode.h"
#endif

// memdbgon must be the last include file in a .cpp file!!!
ConVar hl2sb_dev_msgs( "hl2sb_dev_msgs", "0", FCVAR_ARCHIVE,
	"Print HL2SB diagnostics (script binds, REGISTER, addon mounting, [vtx], panel gc)" );

#include "tier0/memdbgon.h"

ConVar gamemode( "gamemode", "sandbox", FCVAR_ARCHIVE | FCVAR_REPLICATED );
static ConVar sv_allowcslua( "sv_allowcslua", "0", FCVAR_REPLICATED | FCVAR_ARCHIVE | FCVAR_NOTIFY,
	"Allow remote clients to load their own clientside addon Lua." );
static char contentSearchPath[MAX_PATH];
static char baseContentSearchPath[MAX_PATH];  // HL2SB: gamemodes/base/content

static void tag_error (lua_State *L, int narg, int tag) {
  luaL_typerror(L, narg, lua_typename(L, tag));
}


LUALIB_API int luaL_checkboolean (lua_State *L, int narg) {
  int d = lua_toboolean(L, narg);
  if (d == 0 && !lua_isboolean(L, narg))  /* avoid extra test when d is not 0 */
    tag_error(L, narg, LUA_TBOOLEAN);
  return d;
}


LUALIB_API int luaL_optboolean (lua_State *L, int narg,
                                              int def) {
  return luaL_opt(L, luaL_checkboolean, narg, def);
}


#ifdef CLIENT_DLL
lua_State *LGameUI;
#endif

lua_State *L;

// Lua system
bool g_bLuaInitialized;

static int luasrc_print (lua_State *L) {
  int n = lua_gettop(L);  /* number of arguments */
  int i;
  char szLine[2048];
  int nOut = 0;
  szLine[0] = '\0';

  lua_getglobal(L, "tostring");
  for (i=1; i<=n; i++) {
    const char *s;
    lua_pushvalue(L, -1);  /* function to be called */
    lua_pushvalue(L, i);   /* value to print */
    lua_call(L, 1, 1);
    s = lua_tostring(L, -1);  /* get result */
    if (s == NULL)
      return luaL_error(L, LUA_QL("tostring") " must return a string to "
                           LUA_QL("print"));

    // HL2SB: the whole line is assembled first so it can go through the shared
    // message writer (colour + hl2sb_lua.log) in ONE piece -- printing per
    // argument put each fragment in the log as its own line.
    nOut += Q_snprintf( szLine + nOut, sizeof( szLine ) - nOut, "%s%s",
                        ( i > 1 ) ? "\t" : "", s );
    if ( nOut >= (int)sizeof( szLine ) - 1 )
      break;
    lua_pop(L, 1);  /* pop result */
  }

  // Use the current Lua realm color and log the line when enabled.
  luasrc_LuaConsoleMsg( L, szLine, 'I', true );
  return 0;
}


static int luasrc_type (lua_State *L) {
  luaL_checkany(L, 1);
  // The Lua bootstrap captures this primitive before adding named userdata types.
  // Predicates such as isentity must retain access to the underlying Lua type.
  lua_pushstring(L, luaL_typename(L, 1));
  return 1;
}


//-----------------------------------------------------------------------------
// HL2SB: include( name ).
//
// Resolved the Team Sandbox way first -- relative to the CALLING file, which is
// what every existing script here relies on.
//
// GMod's include is a search-path lookup instead, so a GMod file that lives in
// one directory can pull in a file from another.  The case that forced this:
// GMod's lua/includes/vgui_base.lua does include( "vgui/DFrame.lua" ) and the
// controls live in lua/vgui/ -- relative resolution would look for
// lua/includes/vgui/DFrame.lua and fail.  GMod's own derma/init.lua is the same
// shape: it is at lua/derma/ and includes "derma.lua" (fine, relative) while the
// bootstrap at lua/includes/ has to reach "derma/init.lua" (needs the root).
//
// So: relative first, then the GMod roots.  Existing behaviour is untouched --
// anything that resolved before still resolves to the same file.
//-----------------------------------------------------------------------------
static bool LuaFileExists (const char *pszPath) {
  return g_pFullFileSystem && g_pFullFileSystem->FileExists( pszPath, "MOD" );
}

bool luasrc_FindVirtualClassScript( const char *canonical, char *filename, int size )
{
  static const char gamemodesPrefix[] = "gamemodes/";
  static const char classRoot[] = "/entities/";
  if ( Q_strnicmp( canonical, gamemodesPrefix, sizeof( gamemodesPrefix ) - 1 ) )
    return false;

  const char *gamemodeEnd = strchr( canonical + sizeof( gamemodesPrefix ) - 1, '/' );
  if ( !gamemodeEnd || Q_strnicmp( gamemodeEnd, classRoot, sizeof( classRoot ) - 1 ) )
    return false;

  const char *classPath = gamemodeEnd + sizeof( classRoot ) - 1;
  if ( Q_strnicmp( classPath, "weapons/", 8 ) && Q_strnicmp( classPath, "entities/", 9 ) &&
       Q_strnicmp( classPath, "effects/", 8 ) )
    return false;

  char candidate[MAX_PATH];
  Q_snprintf( candidate, sizeof( candidate ), "lua/%s", classPath );
  if ( !LuaFileExists( candidate ) )
    return false;

  Q_strncpy( filename, candidate, size );
  return true;
}

//-----------------------------------------------------------------------------
// HL2SB: collapse "a/./b" and "a/../b".  Relative resolution is what makes
// include( "../autorun/x.lua" ) work at all, but the literal path it builds
// ("lua/includes/../autorun/x.lua") is not something the filesystem opens, so
// every candidate has to be normalised before it is tested.
//-----------------------------------------------------------------------------
static void LuaNormalizeDots (const char *pszIn, char *pszOut, int nOutSize) {
  int nOut = 0;
  const char *p = pszIn;

  while (*p && nOut < nOutSize - 2) {
    if (p[0] == '.' && (p[1] == '/' || p[1] == '\\')) { p += 2; continue; }
    if (p[0] == '.' && p[1] == '.' && (p[2] == '/' || p[2] == '\\')) {
      while (nOut > 0 && pszOut[nOut - 1] != '/' && pszOut[nOut - 1] != '\\') --nOut;
      if (nOut > 0) --nOut;                /* drop the separator as well */
      p += 3;
      continue;
    }
    pszOut[nOut++] = *p++;
  }
  pszOut[nOut] = '\0';
}

//-----------------------------------------------------------------------------
// HL2SB: MOD-relative paths only.  The engine filesystem resolves a path
// against the search paths of the given pathID ("MOD"), so an ABSOLUTE path
// finds nothing -- FileExists answers false and Open fails with
//     cannot open d:/.../lua/includes/extensions/vgui.lua: No such file or directory
// for a file that is plainly there.
//
// Absolute paths reach the loader from TWO directions: include() derives its
// candidate from the calling chunk's name (chunks loaded through
// RelativePathToFullPath have absolute names), and loaders hand
// luasrc_dofile() the RelativePathToFullPath result directly.
//
// How the reverse mapping works, and what NOT to do:
//   * IFileSystem::FullPathToRelativePath() strips the BASE directory, not the
//     game directory: "d:/srceng/hl2sb/lua/x.lua" -> "hl2sb/lua/x.lua".  A path
//     that still names the game directory is not MOD-relative, and every file
//     it pointed at failed with "cannot open hl2sb/lua/...".
//   * GetGameDirectory() alone is not enough either -- its exact spelling
//     varies (trailing separators, case), and files can live under
//     addons/<name>/lua/..., whose absolute path is NOT under the game dir.
//
// So: walk the ACTUAL MOD search-path roots and test the remainder of the
// path against each one; fall back to the game-directory strip, then to
// FullPathToRelativePath with the "hl2sb/" step removed.
//-----------------------------------------------------------------------------
static void LuaMakeRelative (char *pszPath, int nSize) {
  if ( filesystem == NULL || pszPath == NULL || !V_IsAbsolutePath( pszPath ) )
    return;

  char szAbs[MAX_PATH];
  Q_strncpy( szAbs, pszPath, sizeof( szAbs ) );
  for ( char *p = szAbs; *p; ++p )
  {
    if ( *p == '\\' )
      *p = '/';
  }

  char szSearchPaths[ 16384 ] = { 0 };
  // bGetPackFiles=true: pack-backed search paths (GMod .gma addons) must show
  // up as roots, or an absolute path into an archive can never be mapped back
  // to its "addons/<name>.gma/<inner>" form and every loader-open fails.
  filesystem->GetSearchPath( "MOD", true, szSearchPaths, sizeof( szSearchPaths ) );

  char szCandidate[MAX_PATH];
  char szNorm[MAX_PATH];

  char *pRoot = szSearchPaths;
  char *pEnd  = szSearchPaths + Q_strlen( szSearchPaths );

  while ( pRoot < pEnd )
  {
    // split on ';' in place: MSVC's strtok has no reentrant form
    char *pSep = strchr( pRoot, ';' );
    if ( pSep != NULL )
      *pSep = '\0';

    int nLen = (int)Q_strlen( pRoot );

    // GetPathString() hands out Windows backslashes; the input side was
    // normalized above, so the root must be too or the prefix compare below
    // can never match.
    for ( int i = 0; i < nLen; ++i )
    {
      if ( pRoot[ i ] == '\\' )
        pRoot[ i ] = '/';
    }

    while ( nLen > 0 && ( pRoot[ nLen - 1 ] == '/' ) )
      pRoot[ --nLen ] = '\0';

    if ( nLen > 0 && Q_strnicmp( szAbs, pRoot, nLen ) == 0 && szAbs[ nLen ] == '/' )
    {
      Q_strncpy( szCandidate, szAbs + nLen + 1, sizeof( szCandidate ) );
      LuaNormalizeDots( szCandidate, szNorm, sizeof( szNorm ) );
      if ( filesystem->FileExists( szNorm, "MOD" ) )
      {
        Q_strncpy( pszPath, szNorm, nSize );
        return;
      }
    }

    pRoot = ( pSep != NULL ) ? ( pSep + 1 ) : pEnd;
  }

  // FullPathToRelativePath fallback.  It strips the BASE directory, so the
  // result usually still begins with the game directory's own name
  // ("hl2sb/lua/x.lua") -- try dropping that step too.
  char szRelative[MAX_PATH];
  if ( filesystem->FullPathToRelativePath( pszPath, szRelative, sizeof( szRelative ) ) && szRelative[ 0 ] )
  {
    const char *pLua = Q_stristr( szRelative, "/lua/" );
    if ( pLua != NULL )
    {
      Q_strncpy( szCandidate, pLua + 1, sizeof( szCandidate ) );
      if ( filesystem->FileExists( szCandidate, "MOD" ) )
      {
        Q_strncpy( pszPath, szCandidate, nSize );
        return;
      }
    }
    Q_strncpy( pszPath, szRelative, nSize );
  }
}

static const int HL2SB_LUA_FILE_SKIPPED = -1;
enum LuaFileLoadMode
{
  LUA_FILE_EXECUTE,
  LUA_FILE_COMPILE,
  LUA_FILE_REQUIRE,
};
static int HL2SB_LoadLuaFile( lua_State *L, const char *filename, LuaFileLoadMode mode );

static int HL2SB_MountedLuaModuleSearcher( lua_State *L )
{
  size_t length;
  const char *name = luaL_checklstring( L, 1, &length );
  char filename[MAX_PATH] = LUA_PATH_MODULES "/";
  const size_t prefix = sizeof( LUA_PATH_MODULES "/" ) - 1;
  if ( length == 0 || length > sizeof( filename ) - prefix - sizeof( "/init.lua" ) )
    return 0;

  // Match Lua's dotted module names without allowing traversal or absolute paths.
  bool previousSeparator = true;
  for ( size_t i = 0; i < length; ++i )
  {
    const char ch = name[i];
    const bool separator = ch == '.' || ch == '/' || ch == '\\';
    if ( ch == '\0' || ch == ':' || ( separator && previousSeparator ) )
      return 0;
    filename[prefix + i] = separator ? '/' : ch;
    previousSeparator = separator;
  }
  if ( previousSeparator )
    return 0;

  const size_t baseLength = prefix + length;
  static const char *const suffixes[] = { ".lua", "/init.lua" };
  for ( int i = 0; i < ARRAYSIZE( suffixes ); ++i )
  {
    Q_strncpy( filename + baseLength, suffixes[i], sizeof( filename ) - baseLength );
    const int status = HL2SB_LoadLuaFile( L, filename, LUA_FILE_REQUIRE );
    if ( status == 0 )
      return 1; // Let require execute and cache the loader.
    if ( status != HL2SB_LUA_FILE_SKIPPED )
      return lua_error( L );
  }

  lua_pushfstring( L, "\n\tno accessible mounted Lua module '%s' in %s", name, LUA_PATH_MODULES );
  return 1;
}

static int HL2SB_IncludeFile (lua_State *L, bool execute) {
  const int nTop = lua_gettop( L );
  const char *name = luaL_checkstring(L, 1);
  char filename[MAX_PATH] = { 0 }, normalized[MAX_PATH];
  bool found = false;

  // A helper such as vgui.RegisterFile can call include for its caller.
  // Search Lua frames until the relative file exists, skipping C frames.
  for (int level = 1; level < 64; ++level) {
    lua_Debug frame;
    if (!lua_getstack(L, level, &frame)) break;
    lua_getinfo(L, "S", &frame);
    if (!frame.source || frame.source[0] != '@') continue;
    char directory[MAX_PATH], candidate[MAX_PATH];
    Q_strncpy(directory, frame.source + 1, sizeof(directory));
    Q_StripFilename(directory);
    Q_snprintf(candidate, sizeof(candidate), "%s/%s", directory, name);
    LuaNormalizeDots(candidate, normalized, sizeof(normalized));
    LuaMakeRelative(normalized, sizeof(normalized));
    if (LuaFileExists(normalized)) {
      Q_strncpy(filename, normalized, sizeof(filename));
      found = true;
      break;
    }
    // A gamemode class may include a sibling supplied by an addon in lua/.
    if (luasrc_FindVirtualClassScript(normalized, filename, sizeof(filename))) {
      found = true;
      break;
    }
  }
  if (!found) {
    const char *roots[] = { "lua/%s", "lua/includes/%s", "gamemodes/%s", "%s" };
    for (int i = 0; i < ARRAYSIZE(roots); ++i) {
      char candidate[MAX_PATH];
      Q_snprintf(candidate, sizeof(candidate), roots[i], name);
      LuaNormalizeDots(candidate, normalized, sizeof(normalized));
      LuaMakeRelative(normalized, sizeof(normalized));
      if (LuaFileExists(normalized)) {
        Q_strncpy(filename, normalized, sizeof(filename));
        found = true;
        break;
      }
    }
  }
  if (!found) Q_strncpy(filename, name, sizeof(filename));
  if ( HL2SB_LoadLuaFile( L, filename, execute ? LUA_FILE_EXECUTE : LUA_FILE_COMPILE ) != 0 ) {
    lua_settop( L, nTop );
    return 0;
  }
  // An included chunk may return functions, tables or multiple values.
  return lua_gettop( L ) - nTop;
}

static int luasrc_include( lua_State *L ) {
  return HL2SB_IncludeFile( L, true );
}

static int luasrc_CompileFile( lua_State *L ) {
  return HL2SB_IncludeFile( L, false );
}

static int luasrc_GetGamemode( lua_State *state ) {
  lua_getglobal( state, "_GAMEMODE" );
  return 1;
}

static int luasrc_DeriveGamemode( lua_State *state ) {
  const char *name = luaL_checkstring( state, 1 );
  lua_getglobal( state, "GM" );
  if ( lua_istable( state, -1 ) ) {
    lua_pushstring( state, name );
    lua_setfield( state, -2, "__base" );
  }
  lua_pop( state, 1 );
  return 0;
}

void HL2SB_OpenLuaHTTP( lua_State *state );
void HL2SB_CancelLuaHTTP( lua_State *state );

static const luaL_Reg base_funcs[] = {
  {"print", luasrc_print},
  {"type", luasrc_type},
  {"include", luasrc_include},
  {"CompileFile", luasrc_CompileFile},
  {"GetGamemode", luasrc_GetGamemode},
  {"DeriveGamemode", luasrc_DeriveGamemode},
  {NULL, NULL}
};

#if defined( CLIENT_DLL ) && !defined( NO_STEAM )
LUA_API void luasrc_report_error( lua_State *L, const char *pszError );

class CLuaWorkshopFileInfo
{
public:
  CLuaWorkshopFileInfo( lua_State *state, ISteamUGC *ugc, UGCQueryHandle_t query,
                       int callback )
    : m_pState( state ), m_pUGC( ugc ), m_Query( query ),
      m_nCallback( callback ), m_bDone( false ) {}

  ~CLuaWorkshopFileInfo()
  {
    m_Result.Cancel();
    if ( m_pUGC && m_Query != k_UGCQueryHandleInvalid &&
         steamapicontext && steamapicontext->SteamUGC() == m_pUGC )
      m_pUGC->ReleaseQueryUGCRequest( m_Query );
    luaL_unref( m_pState, LUA_REGISTRYINDEX, m_nCallback );
  }

  void Complete( SteamUGCQueryCompleted_t *result, bool failed )
  {
    m_bDone = true;
    SteamUGCDetails_t details;
    const bool valid = !( failed || !result || result->m_eResult != k_EResultOK ||
         result->m_unNumResultsReturned == 0 ||
         !m_pUGC->GetQueryUGCResult( m_Query, 0, &details ) ||
         details.m_eResult != k_EResultOK );

    const int top = lua_gettop( m_pState );
    lua_rawgeti( m_pState, LUA_REGISTRYINDEX, m_nCallback );
    if ( !valid )
      lua_pushnil( m_pState );
    else
    {
    lua_newtable( m_pState );
    char id[32];
    Q_snprintf( id, sizeof(id), "%llu", (unsigned long long)details.m_nPublishedFileId );
    lua_pushstring( m_pState, id ); lua_setfield( m_pState, -2, "id" );
    lua_pushstring( m_pState, details.m_rgchTitle ); lua_setfield( m_pState, -2, "title" );
    lua_pushstring( m_pState, details.m_rgchDescription ); lua_setfield( m_pState, -2, "description" );
    lua_pushnumber( m_pState, details.m_flScore ); lua_setfield( m_pState, -2, "score" );
    lua_pushinteger( m_pState, details.m_nFileSize ); lua_setfield( m_pState, -2, "size" );
    lua_pushinteger( m_pState, details.m_rtimeCreated ); lua_setfield( m_pState, -2, "created" );
    lua_pushinteger( m_pState, details.m_rtimeUpdated ); lua_setfield( m_pState, -2, "updated" );
    lua_pushstring( m_pState, details.m_rgchTags ); lua_setfield( m_pState, -2, "tags" );
    lua_pushboolean( m_pState, details.m_bBanned ); lua_setfield( m_pState, -2, "banned" );
    lua_pushboolean( m_pState, details.m_bAcceptedForUse ); lua_setfield( m_pState, -2, "accepted" );
    lua_pushinteger( m_pState, details.m_unVotesUp ); lua_setfield( m_pState, -2, "up" );
    lua_pushinteger( m_pState, details.m_unVotesDown ); lua_setfield( m_pState, -2, "down" );
    lua_pushnumber( m_pState, (double)details.m_unVotesUp + details.m_unVotesDown );
    lua_setfield( m_pState, -2, "total" );
    Q_snprintf( id, sizeof(id), "%llu", (unsigned long long)details.m_ulSteamIDOwner );
    lua_pushstring( m_pState, id ); lua_setfield( m_pState, -2, "owner" );
    Q_snprintf( id, sizeof(id), "%llu", (unsigned long long)details.m_hFile );
    lua_pushstring( m_pState, id ); lua_setfield( m_pState, -2, "fileid" );
    Q_snprintf( id, sizeof(id), "%llu", (unsigned long long)details.m_hPreviewFile );
    lua_pushstring( m_pState, id ); lua_setfield( m_pState, -2, "previewid" );
    lua_pushinteger( m_pState, details.m_nPreviewFileSize ); lua_setfield( m_pState, -2, "previewsize" );
    lua_pushinteger( m_pState, details.m_eVisibility ); lua_setfield( m_pState, -2, "visibility" );
    char previewURL[512] = { 0 };
    if ( !m_pUGC->GetQueryUGCPreviewURL( m_Query, 0, previewURL, sizeof(previewURL) ) )
      previewURL[0] = 0;
    lua_pushstring( m_pState, previewURL ); lua_setfield( m_pState, -2, "previewurl" );
    lua_newtable( m_pState );
    if ( details.m_unNumChildren > 0 && details.m_unNumChildren <= 10000 )
    {
      CUtlVector<PublishedFileId_t> children;
      children.SetCount( details.m_unNumChildren );
      if ( m_pUGC->GetQueryUGCChildren( m_Query, 0, children.Base(), children.Count() ) )
        for ( int i = 0; i < children.Count(); ++i )
        {
          Q_snprintf( id, sizeof(id), "%llu", (unsigned long long)children[i] );
          lua_pushstring( m_pState, id ); lua_rawseti( m_pState, -2, i + 1 );
        }
    }
    lua_setfield( m_pState, -2, "children" );
    lua_newtable( m_pState );
    const uint32 previews = m_pUGC->GetQueryUGCNumAdditionalPreviews( m_Query, 0 );
    for ( uint32 i = 0; i < previews && i < 10000; ++i )
    {
      char url[512] = { 0 };
      bool image = false;
      if ( !m_pUGC->GetQueryUGCAdditionalPreview( m_Query, 0, i, url, sizeof(url), &image ) )
        continue;
      lua_newtable( m_pState );
      lua_pushstring( m_pState, url ); lua_setfield( m_pState, -2, "url" );
      lua_pushinteger( m_pState, image ? 0 : 1 ); lua_setfield( m_pState, -2, "type" );
      lua_rawseti( m_pState, -2, i + 1 );
    }
    lua_setfield( m_pState, -2, "extra_previews" );
    ISteamFriends *friends = steamapicontext ? steamapicontext->SteamFriends() : NULL;
    const char *ownerName = friends ? friends->GetFriendPersonaName( CSteamID( details.m_ulSteamIDOwner ) ) : NULL;
    lua_pushstring( m_pState, ownerName ? ownerName : "Unnammed Player" );
    lua_setfield( m_pState, -2, "ownername" );
    lua_pushboolean( m_pState, ( m_pUGC->GetItemState( details.m_nPublishedFileId ) & k_EItemStateInstalled ) != 0 );
    lua_setfield( m_pState, -2, "installed" );
    }
    if ( lua_pcall( m_pState, 1, 0, 0 ) != 0 )
      luasrc_report_error( m_pState, lua_tostring( m_pState, -1 ) );
    lua_settop( m_pState, top );
  }

  lua_State *m_pState;
  ISteamUGC *m_pUGC;
  UGCQueryHandle_t m_Query;
  int m_nCallback;
  bool m_bDone;
  CCallResult<CLuaWorkshopFileInfo, SteamUGCQueryCompleted_t> m_Result;
};

class CLuaWorkshopRequests : public CAutoGameSystemPerFrame
{
public:
  void Update( float )
  {
    for ( int i = m_Requests.Count() - 1; i >= 0; --i )
    {
      if ( !m_Requests[i]->m_bDone && m_Requests[i]->m_Query == k_UGCQueryHandleInvalid )
        m_Requests[i]->Complete( NULL, true );
      if ( m_Requests[i]->m_bDone )
      {
        delete m_Requests[i];
        m_Requests.FastRemove( i );
      }
    }
  }
  void Clear( lua_State *state )
  {
    for ( int i = m_Requests.Count() - 1; i >= 0; --i )
      if ( m_Requests[i]->m_pState == state )
      {
        delete m_Requests[i];
        m_Requests.FastRemove( i );
      }
  }
  CUtlVector<CLuaWorkshopFileInfo *> m_Requests;
};
static CLuaWorkshopRequests s_LuaWorkshopRequests;
#endif

#ifdef CLIENT_DLL
int HL2SB_WorkshopDownloadPreview( lua_State *state );
void HL2SB_WorkshopCancelPreviewDownloads( lua_State *state );

static uint64 ParseWorkshopId( lua_State *L )
{
  const char *text = luaL_checkstring( L, 1 );
  // Keep published IDs as decimal strings rather than losing uint64 precision.
  uint64 id = 0;
  for ( const char *p = text; *p; ++p )
  {
    if ( *p < '0' || *p > '9' || id > ( ~(uint64)0 - (*p - '0') ) / 10 )
      return 0;
    id = id * 10 + (*p - '0');
  }
  return id;
}

static int luasrc_WorkshopIsSubscribed( lua_State *L )
{
  const uint64 id = ParseWorkshopId( L );
  bool subscribed = false;
#ifndef NO_STEAM
  ISteamUGC *ugc = steamapicontext ? steamapicontext->SteamUGC() : NULL;
  subscribed = id && ugc && ( ugc->GetItemState( id ) & k_EItemStateSubscribed );
#endif
  lua_pushboolean( L, subscribed );
  return 1;
}

static int luasrc_WorkshopViewFile( lua_State *L )
{
  const uint64 id = ParseWorkshopId( L );
#ifndef NO_STEAM
  ISteamFriends *friends = steamapicontext ? steamapicontext->SteamFriends() : NULL;
  if ( id && friends )
  {
    char url[128];
    V_snprintf( url, sizeof(url), "https://steamcommunity.com/sharedfiles/filedetails/?id=%llu",
                static_cast<unsigned long long>( id ) );
    friends->ActivateGameOverlayToWebPage( url );
  }
#endif
  return 0;
}

static int luasrc_WorkshopFileInfo( lua_State *L )
{
  const uint64 id = ParseWorkshopId( L );
  luaL_checktype( L, 2, LUA_TFUNCTION );
  if ( id == 0 )
    return 0;
#ifndef NO_STEAM
  ISteamUGC *ugc = steamapicontext ? steamapicontext->SteamUGC() : NULL;
  PublishedFileId_t published = id;
  UGCQueryHandle_t query = ugc ? ugc->CreateQueryUGCDetailsRequest( &published, 1 ) : k_UGCQueryHandleInvalid;
  if ( query != k_UGCQueryHandleInvalid )
  {
    ugc->SetReturnChildren( query, true );
    if ( lua_toboolean( L, 3 ) )
    {
      ugc->SetReturnLongDescription( query, true );
      ugc->SetReturnAdditionalPreviews( query, true );
    }
  }
  SteamAPICall_t call = query != k_UGCQueryHandleInvalid ? ugc->SendQueryUGCRequest( query ) : k_uAPICallInvalid;
  if ( !ugc )
    Warning( "[Lua] steamworks.FileInfo: Steam UGC is unavailable; the active Steam backend cannot query workshop metadata.\n" );
  if ( query != k_UGCQueryHandleInvalid && call == k_uAPICallInvalid )
  {
    ugc->ReleaseQueryUGCRequest( query );
    query = k_UGCQueryHandleInvalid;
  }
  lua_pushvalue( L, 2 );
  CLuaWorkshopFileInfo *request = new CLuaWorkshopFileInfo(
    L, ugc, query, luaL_ref( L, LUA_REGISTRYINDEX ) );
  s_LuaWorkshopRequests.m_Requests.AddToTail( request );
  if ( call != k_uAPICallInvalid )
    request->m_Result.Set( call, request, &CLuaWorkshopFileInfo::Complete );
#endif
  return 0;
}

static void HL2SB_OpenWorkshopLibrary( lua_State *L )
{
  lua_getglobal( L, "steamworks" );
  if ( !lua_istable( L, -1 ) )
  {
    lua_pop( L, 1 );
    lua_newtable( L );
  }
  lua_pushcfunction( L, luasrc_WorkshopFileInfo );
  lua_setfield( L, -2, "FileInfo" );
  lua_pushcfunction( L, luasrc_WorkshopIsSubscribed );
  lua_setfield( L, -2, "IsSubscribed" );
  lua_pushcfunction( L, luasrc_WorkshopViewFile );
  lua_setfield( L, -2, "ViewFile" );
  lua_pushcfunction( L, HL2SB_WorkshopDownloadPreview );
  lua_setfield( L, -2, "Download" );
  lua_setglobal( L, "steamworks" );
}
#endif

static void base_open (lua_State *L) {
  HL2SB_OpenLuaHTTP( L );
  /* set global _R */
  lua_pushvalue(L, LUA_REGISTRYINDEX);
  lua_setglobal(L, "_R");
  // Modules capture this library before a gamemode has been selected.
  lua_newtable( L );
  lua_pushcfunction( L, luasrc_GetGamemode );
  lua_setfield( L, -2, "GetGamemode" );
  lua_setglobal( L, "gmod" );
  /* open lib into global table */
  luaL_register(L, "_G", base_funcs);
  lua_pop(L, 1);

  // Retain the legacy APIs that LuaJIT's standard libraries omit.
  luasrc_dostring( L,
    "table.setn = table.setn or function( t, n ) return t end\n"
    "string.gfind = string.gfind or string.gmatch\n" );

  /* set global _E */
  lua_newtable(L);
  lua_setglobal(L, "_E");
#ifdef CLIENT_DLL
  lua_pushboolean(L, 1);
  lua_setglobal(L, "_CLIENT");  /* set global _CLIENT */
  /* GMod SWEP compat: stock scripts branch on SERVER/CLIENT. */
  lua_pushboolean(L, 0);
  lua_setglobal(L, "SERVER");
  lua_pushboolean(L, 1);
  lua_setglobal(L, "CLIENT");
#else
  lua_pushboolean(L, 1);
  lua_setglobal(L, "_GAME");  /* set global _GAME */
  /* GMod SWEP compat: stock scripts branch on SERVER/CLIENT. */
  lua_pushboolean(L, 1);
  lua_setglobal(L, "SERVER");
  lua_pushboolean(L, 0);
  lua_setglobal(L, "CLIENT");
#endif
}


void luasrc_setmodulepaths(lua_State *L) {
  lua_getglobal(L, LUA_LOADLIBNAME);
#ifdef CLIENT_DLL
	const char *gamePath = engine->GetGameDirectory();
#else
	char gamePath[ 256 ];
	engine->GetGameDir( gamePath, 256 );
#endif

  //Andrew; set package.cpath.
  lua_getfield(L, -1, "cpath");
  //MAX_PATH + package.cpath:len();
  char lookupCPath[MAX_PATH+99];
  Q_snprintf( lookupCPath, sizeof( lookupCPath ), "%s/%s;%s", gamePath,
#ifdef _WIN32
    LUA_PATH_MODULES "\\?.dll",
#elif _LINUX
    LUA_PATH_MODULES "/?.so",
#endif
	luaL_checkstring(L, -1) );
  Q_strlower( lookupCPath );
  Q_FixSlashes( lookupCPath );
  lua_pop(L, 1);  /* pop result */
  lua_pushstring(L, lookupCPath);
  lua_setfield(L, -2, "cpath");

  //Andrew; set package.path.
  lua_getfield(L, -1, "path");
  //MAX_PATH + package.path:len();
  char lookupPath[MAX_PATH+197];
  Q_snprintf( lookupPath, sizeof( lookupPath ), "%s/%s;%s", gamePath, LUA_PATH_MODULES "/?.lua", luaL_checkstring(L, -1) );
  Q_strlower( lookupPath );
  Q_FixSlashes( lookupPath );
  lua_pop(L, 1);  /* pop result */
  lua_pushstring(L, lookupPath);
  lua_setfield(L, -2, "path");

  lua_pop(L, 1);  /* pop result */

  // HL2SB (sbrust): GMod 式第三方二进制模块搜索器（lua/bin/gm{sv,cl}_*.dll，
  // gmod13_open 入口）。绝对路径来自这里的 gamePath -- 安卓上 cwd 是 "/"，
  // 相对路径的 loadlib 必然失败，所以模块路径从第一天起就用绝对路径。
  HL2SB_InstallBinaryModuleSearcher( L, gamePath );

  // The stock Lua searcher uses stdio, so it cannot see mounted addon paths.
  // Keep the existing preload, disk Lua and GMod binary searchers in order.
  lua_getglobal( L, "table" );
  lua_getfield( L, -1, "insert" );
  lua_getglobal( L, LUA_LOADLIBNAME );
  lua_getfield( L, -1, "searchers" );
  if ( lua_isnil( L, -1 ) )
  {
    lua_pop( L, 1 );
    lua_getfield( L, -1, "loaders" );
  }
  lua_remove( L, -2 );
  lua_pushinteger( L, 4 ); // After the GMod binary searcher at index 3.
  lua_pushcfunction( L, HL2SB_MountedLuaModuleSearcher );
  lua_call( L, 3, 0 );
  lua_pop( L, 1 );

  // HL2SB (sbrust): GMod 的 lua_shared 把 g_pFullFileSystem / cvar 两个引擎
  // 接口指针作为数据导出给第三方模块；本分叉的槽位在 lua_shared.dll 里，
  // 这里（菜单/服务端/客户端三处状态初始化都会走到）灌入本 realm 已就绪的
  // 真指针。g_pCVar 由引擎在 convar 系统起来时填充（public/icvar.h）。
  HL2SB_InitializeEngineInterfaces( g_pFullFileSystem, g_pCVar );
}

#ifdef CLIENT_DLL
// Defined below (HL2SB_LuaPanic); the menu state gets it too, otherwise an
// unprotected error in a GameUI script aborts the process the same way.
static int HL2SB_LuaPanic( lua_State *pL );
extern void HL2SB_RegisterConsoleGlobals( lua_State *state );
extern void HL2SB_RegisterLegacyGlobalEnums( lua_State *state );

static int HL2SB_GlobalSetClipboardText( lua_State *state )
{
  const char *text = luaL_checkstring( state, 1 );
  const size_t length = strlen( text );
  if ( length + 1 >= 0x100000 || !vgui::system() )
    return 0;

  CUtlVector<wchar_t> converted;
  converted.SetCount( static_cast<int>( length + 1 ) );
  V_UTF8ToUnicode( text, converted.Base(), converted.Count() * sizeof( wchar_t ) );
  vgui::system()->SetClipboardText( converted.Base(), static_cast<int>( wcslen( converted.Base() ) + 1 ) );
  return 0;
}

static void HL2SB_RegisterClipboardGlobal( lua_State *state )
{
  lua_pushcfunction( state, HL2SB_GlobalSetClipboardText );
  lua_setglobal( state, "SetClipboardText" );
}

void luasrc_init_gameui (void) {
  LGameUI = luaL_newstate();
  lua_atpanic( LGameUI, HL2SB_LuaPanic );

  LuaPrepare_Init();

  luaL_openlibs(LGameUI);
  base_open(LGameUI);
  HL2SB_RegisterConsoleGlobals( LGameUI );
  HL2SB_RegisterLegacyGlobalEnums( LGameUI );
  HL2SB_RegisterClipboardGlobal( LGameUI );
  lua_pushboolean(LGameUI, 1);
  lua_setglobal(LGameUI, "_GAMEUI");  /* set global _GAMEUI */

  /* The menu state is client-side and has its own menu marker. */
  lua_pushboolean(LGameUI, 1);
  lua_setglobal(LGameUI, "MENU_DLL");
  lua_pushboolean(LGameUI, 1);
  lua_setglobal(LGameUI, "CLIENT");
  lua_pushboolean(LGameUI, 0);
  lua_setglobal(LGameUI, "SERVER");

  struct MenuEnumValue { const char *name; int value; };
  static const MenuEnumValue menuEnums[] = {
    { "NODOCK", vgui::Panel::DOCK_NONE },
    { "FILL", vgui::Panel::DOCK_FILL },
    { "LEFT", vgui::Panel::DOCK_LEFT },
    { "RIGHT", vgui::Panel::DOCK_RIGHT },
    { "TOP", vgui::Panel::DOCK_TOP },
    { "BOTTOM", vgui::Panel::DOCK_BOTTOM },
    { "MOUSE_LEFT", MOUSE_LEFT },
    { "MOUSE_RIGHT", MOUSE_RIGHT },
    { "MOUSE_MIDDLE", MOUSE_MIDDLE },
  };
  for ( unsigned int i = 0; i < sizeof(menuEnums) / sizeof(menuEnums[0]); ++i ) {
    lua_pushinteger( LGameUI, menuEnums[i].value );
    lua_setglobal( LGameUI, menuEnums[i].name );
  }

  /* HL2SB: this function opens every library straight from its own C frame -
     no lua_CFunction LUA_MINSTACK guarantee backs it - and luaL_register
     leaves each library table sitting on the stack.  The base frame's
     api_check line is ~20 slots up and a long open sequence outgrows it:
     luaopen_Systems pushed past it at startup and the 2026-09-23 api
     guard aborted (hl2sb_api_stack_overflow.log: top=22 stacksize=40).
     Raise the frame once, before the opens start. */
  lua_checkstack( LGameUI, 128 );

  luasrc_setmodulepaths(LGameUI);

  luaopen_ConCommand(LGameUI);
  luaopen_ConVar(LGameUI);
  luaopen_dbg(LGameUI);
  luaopen_engine(LGameUI);
  luaopen_enginevgui(LGameUI);
  luaopen_FCVAR(LGameUI);
  luaopen_KeyValues(LGameUI);
  // HL2SB: Localizations (g_pVGuiLocalize bridge: Find / AddString).  Static
  // control text resolves "#token" through vgui on its own, but composite
  // strings (e.g. "%d 位玩家") need the phrase as a Lua string first, so the
  // start-game dialog calls Localizations.Find() before formatting.
  luaopen_Localizations(LGameUI);
  luaopen_Panel(LGameUI);
  luaopen_surface(LGameUI);
  // The menu realm uses Material() through util.lua and the GMod crosshair
  // editor. ITexture installs the constructors and extends the material metatable.
  luaopen_IMaterial(LGameUI);
  luaopen_ITexture(LGameUI);
  luaopen_vgui(LGameUI);

  /*
  ** HL2SB: the rest of what a main menu UI needs, so the mod can build one there the
  ** way Garry's Mod does -- its error viewer, for instance, is part of the menu.
  **
  ** Experiment: Source solves the same problem by opening every library with a realm
  ** flag and running their includes/init.lua.  HL2SB has no realm flags on its library
  ** table, and its Team Sandbox era modules are not all menu-safe, so this opens the
  ** specific set the UI actually uses and loads the specific files in dependency
  ** order.  Everything here is additive: the in-game state keeps opening its own set
  ** through luasrc_openlibs and is untouched.
  **
  ** Order matters -- extensions/table.lua provides table.merge, which
  ** extensions/vgui.lua calls, and both must precede the modules that use them.
  */
#ifdef CLIENT_DLL
  // HL2SB: the menu realm's own library (game/client/lua/lua_gameui_menu.cpp): the vgui
  // layout pass this realm never runs, so menu dialogs come up with every control at
  // (0,0).  Declared here rather than in a shared header because the file is client-only
  // (LUALIB_API already carries the linkage, so no extra "extern" - that combination
  // raised C2159).
  LUALIB_API int luaopen_gameui_menu (lua_State *L);

  luaopen_QAngle(LGameUI);
  luaopen_gpGlobals(LGameUI);
  luaopen_input(LGameUI);
  luaopen_Color(LGameUI);  // ColorToHSV / HSVToColor / ColorToHSL / HSLToColor
  // HL2SB: Vector/VMatrix too.  lua/includes/util.lua runs
  // `vector_origin = Vector( 0, 0, 0 )` AT LOAD TIME (util.lua:240), and
  // without the constructor the whole file aborts half way -- taking
  // AccessorFunc / DEFINE_BASECLASS / IsValid with it, which is what left the
  // derma controls unregistered in the menu realm.
  luaopen_Vector(LGameUI);

  // HL2SB: HL2SB_MenuLayout( panel ) / HL2SB_MenuDumpLayout( panel ) - see the header
  // comment in lua_gameui_menu.cpp.  The menu dialogs call the first one after opening:
  // without it SetPos() never lands and every control stacks at (0,0).
  luaopen_gameui_menu(LGameUI);
  luaopen_VMatrix(LGameUI);

  // GMod's file library.  Without it the menu state's only file access is Lua's
  // `io`, which cannot enumerate a folder -- and lua/gameui/contentsubgames.lua
  // needs file.Find / file.Exists to list the Source games installed next to
  // this one (path ID "BASE_PATH").  GMod opens file.* in its menu realm too;
  // that is what its "LuaMenu" path ID is for.
  luaopen_Files(LGameUI);
  luaopen_Sql(LGameUI);

  // HL2SB: platform facts for the menu realm (system.IsAndroid() picks the
  // touch layout in the Addons dialog, the same switch the derma skin's
  // hl2sb_touch_ui default applies in the client realm).  Opened before the
  // alias pass so the lowercase "system" spelling appears with the rest.
  luaopen_Systems(LGameUI);

  // ...and the GMod SPELLINGS for every library opened above.  luaopen_Files
  // publishes "Files"; GMod scripts (and lua/gameui/*.lua) ask for `file`.  The
  // game realms get this from luasrc_openlibs, which this state never calls --
  // so before this, contentsubgames.lua's own `if ( not file ) then return end`
  // guard fired and the Content dialog came up empty with nothing in the log.
  luasrc_install_gmod_lib_aliases(LGameUI);

  // The scripted control factories, normally opened by lsrcinit for the in-game
  // state (see the .vpc entries for scripted_controls/*).
  luaopen_vgui_Panel(LGameUI);  luaopen_vgui_Frame(LGameUI);
  luaopen_vgui_Button(LGameUI);
  luaopen_Label(LGameUI);
  luaopen_TextEntry(LGameUI);

  // HL2SB: the main-menu Addons dialog talks straight to the mount layer
  // (mountaddons.cpp) instead of going through a console command -- it needs
  // the "did it take effect now?" answer back.
  HL2SB_LuaRegisterAddons(LGameUI);

  // HL2SB: the main-menu Lua error viewer (lua/gameui/luaerrorsdialog.lua)
  // reads the collector and copies error text through these globals.
  HL2SB_LuaRegisterErrorCollector(LGameUI);

  luasrc_register_metatable_globals( LGameUI );
  if ( luasrc_dofile( LGameUI, LUA_ROOT "/includes/util.lua" ) != 0 )
    luasrc_LuaWarnMsgF( "HL2SB: menu type helpers failed to load\n" );
  if ( luasrc_dofile( LGameUI, LUA_PATH_MODULES "/utf8.lua" ) != 0 )
    luasrc_LuaWarnMsgF( "HL2SB: menu UTF-8 module failed to load\n" );

  lua_getglobal( LGameUI, "util" );
  if ( !lua_istable( LGameUI, -1 ) )
  {
    lua_pop( LGameUI, 1 );
    lua_newtable( LGameUI );
    lua_setglobal( LGameUI, "util" );
  }
  else
    lua_pop( LGameUI, 1 );
  extern void HL2SB_InstallMenuUtilBindings( lua_State *state );
  HL2SB_InstallMenuUtilBindings( LGameUI );
  extern void HL2SB_RegisterAchievements( lua_State *state, bool menu );
  HL2SB_RegisterAchievements( LGameUI, true );

  if ( luasrc_dofile( LGameUI, LUA_PATH_EXTENSIONS "/client/globals.lua" ) != 0 )
    luasrc_LuaWarnMsgF( "HL2SB: menu client globals failed to load\n" );

  static const char *const menuFiles[] = {
    LUA_PATH_EXTENSIONS "/table.lua",     // table.merge, used by vgui.register
    LUA_PATH_EXTENSIONS "/string.lua",
    LUA_PATH_EXTENSIONS "/math.lua",      // math.Round etc. -- the crosshair editor's preview draws with it
    LUA_PATH_EXTENSIONS "/vgui.lua",      // vgui.register
    // HL2SB: the panel extension defines the GMod global ToPanel, which
    // lua/gameui/basepanel.lua calls (basepanel.lua:29) and the derma controls
    // rely on.  Without it the Content dialog died on
    // "attempt to call a nil value (global 'ToPanel')".
    LUA_PATH_EXTENSIONS "/panel.lua",
    LUA_PATH_MODULES "/hook.lua",         // hook.add("LuaError", ...)
    LUA_PATH_MODULES "/concommand.lua",   // concommand.Create
    LUA_PATH_EXTENSIONS "/util.lua",
    LUA_ROOT "/includes/util/sql.lua",
    // HL2SB: the reference menu init requires the draw module; DNumberScratch
    // (inside every DNumSlider) paints itself with draw.RoundedBoxEx.
    LUA_PATH_MODULES "/draw.lua",
    NULL
  };

  for (int i = 0; menuFiles[i] != NULL; ++i) {
    // Non-fatal: a missing optional dependency must not take the menu down, and
    // luasrc_dofile already reports what went wrong.
    if (luasrc_dofile(LGameUI, menuFiles[i]) != 0)
      luasrc_LuaWarnMsgF("HL2SB: main menu module failed to load: %s\n", menuFiles[i]);
  }

#ifndef _WIN32
  // The util extension installs its own binary module query while loading.
  HL2SB_InstallBinaryModuleQuery( LGameUI );
#endif

  extern void HL2SB_InstallMenuLanguageRefresh( lua_State *state );
  HL2SB_InstallMenuLanguageRefresh( LGameUI );

  extern void HL2SB_MenuInstallTimer( lua_State *state );
  HL2SB_MenuInstallTimer( LGameUI );
  if (luasrc_dofile(LGameUI, LUA_PATH_MODULES "/cookie.lua") != 0)
    luasrc_LuaWarnMsgF("HL2SB: menu cookie initialization failed\n");

  // ---------------------------------------------------------------------------
  // HL2SB: the GMod-style derma stack in the menu realm, so main-menu dialogs
  // are real DFrames (the Addons dialog is built on DFrame/DScrollPanel/
  // DCheckBoxLabel/DButton/DTextEntry).  derma/init.lua's realm guard already
  // accepts _GAMEUI; what the menu state lacks versus the client realm is the
  // loader and two globals:
  //
  //   * FindMetaTable -- DFrame.lua captures the Panel metatable with it at
  //     load time (lsrcinit.cpp's lua_metatable_funcs),
  //   * include()     -- derma/init.lua and includes/vgui_base.lua load
  //     lua-root relative files through it.
  //
  // Both load steps are non-fatal: a control file that cannot load must not
  // take the main menu down (the same rule the menuFiles loop follows).
  // ---------------------------------------------------------------------------
  luasrc_register_metatable_globals(LGameUI);

  // NOTE: include() is NOT shimmed here.  base_open() already published the
  // engine's own luasrc_include, which does the same caller-relative-then-roots
  // search; an earlier menu shim replaced it (and lost the lua/includes/ root).
  // What it did need is ".." normalisation, which now lives in luasrc_include.

  // GMod's type helpers (isstring / istable / ispanel / isentity, and the
  // GMod `type` override) live in lua/includes/util.lua, which the client
  // realm loads from init.lua and the menu realm never did -- derma calls
  // istable at load time and died with
  // "attempt to call a nil value (global 'istable')" (hl2sb_derma.lua:190).
  // Type helpers were loaded before the dispatch modules captured them.

  // GMod's DEFINE_BASECLASS is a PREPROCESSOR keyword here (see the rewrite pass
  // below): it expands to `local BaseClass = baseclass.Get( "X" )`, so the
  // module has to exist in whatever realm runs such a file.
  if (luasrc_dofile(LGameUI, LUA_ROOT "/includes/modules/baseclass.lua") != 0)
    luasrc_LuaWarnMsgF("HL2SB: menu realm: baseclass module failed to load\n");

  // The GMod menu realm pulls in the full panel extension, not just the
  // scripted-panel registry: Panel:GetSkin lives in it (the crosshair editor
  // died in DLabel's ApplySchemeSettings on the missing method), and it is the
  // file that includes the registry itself.  Same order as the client realm's
  // compat chain: panel extension, then Derma, then the default skin, then
  // the control library.
  if (luasrc_dofile(LGameUI, LUA_PATH_EXTENSIONS "/client/panel.lua") != 0)
    luasrc_LuaWarnMsgF("HL2SB: menu realm: panel extension failed to load\n");

  if (luasrc_dofile(LGameUI, LUA_ROOT "/derma/init.lua") != 0)
    luasrc_LuaWarnMsgF("HL2SB: menu realm: Derma initialization failed\n");
  if (luasrc_dofile(LGameUI, LUA_ROOT "/skins/default.lua") != 0)
    luasrc_LuaWarnMsgF("HL2SB: menu realm: default skin failed to load\n");
  if (luasrc_dofile(LGameUI, LUA_ROOT "/includes/vgui_base.lua") != 0)
    luasrc_LuaWarnMsgF("HL2SB: menu realm: VGUI control library failed to load\n");

  // NOTE: the derma stack above is exactly the set the reference menu loader
  // pulls (panel extension, derma core, default skin, control library).  An
  // earlier attempt at loading MORE of lua/derma here registered nothing --
  // every control died in vgui.Register with "base class 'Panel' is not an
  // engine class and not a registered control" -- so the list stays at these
  // four steps; anything beyond them still belongs to the client realm.

  // ---------------------------------------------------------------------------
  // HL2SB: menu-realm self check.  Every UI bug in this realm so far had the
  // same shape: something the CLIENT realm loads (a library, a global, a
  // loader rule) was missing HERE, and it surfaced much later as "a panel
  // behaves strangely" -- a nil DLabel, a monochrome error window, an invisible
  // frame.  One line at startup naming what is missing is worth more than any
  // of those symptoms: it says whether the environment is complete.
  // ---------------------------------------------------------------------------
  static const char *const s_pMenuSelfCheck =
    "local need = { 'include', 'istable', 'isfunction', 'ispanel', 'AccessorFunc',"
    " 'ToPanel', 'IsValid', 'Msg', 'MsgN', 'Warning', 'ErrorNoHalt', 'surface',"
    " 'vgui', 'file', 'baseclass', 'ConVar', 'GetConVar_Internal', 'Material', 'C_Material' }\n"
    "local missing = {}\n"
    "for _, n in ipairs( need ) do\n"
    "  if ( _G[ n ] == nil ) then missing[ #missing + 1 ] = n end\n"
    "end\n"
    "-- The engine control factories the menu UI is built from.\n"
    "if ( vgui ~= nil ) then\n"
    "  for _, c in ipairs( { 'Frame', 'Label', 'Button', 'CheckButton', 'TextEntry', 'Panel' } ) do\n"
    "    if ( rawget( vgui, c ) == nil ) then missing[ #missing + 1 ] = 'factory:vgui.' .. c end\n"
    "  end\n"
    "end\n"
    "if ( #missing > 0 ) then\n"
    "  Msg( '[HL2SB] menu realm: MISSING ' .. table.concat( missing, ', ' ) .. '\\n' )\n"
    "else\n"
    "  Msg( '[HL2SB] menu realm: OK (control factories + globals + loaders complete)\\n' )\n"
    "end\n";

  luasrc_dostring(LGameUI, s_pMenuSelfCheck);
#endif

  luasrc_LuaInfoMsgF("Lua Menu initialized (" LUA_VERSION ")\n");
}

void luasrc_shutdown_gameui (void) {
  luasrc_dostring( LGameUI, "if hook and hook.Run then hook.Run('ShutDown') end" );
  ResetGameUIConCommandDatabase();
  extern void ResetGameUIConVarDatabase( void );
  ResetGameUIConVarDatabase();

  // HL2SB (sbrust): GMod 的 gmod13_close 生命周期 -- 状态销毁前逐个通知
  // 已加载的二进制模块（见 lua/src/hl2sb_binmod.c）。
  HL2SB_RunBinaryModuleCloses( LGameUI );
  // Shutdown hooks can still schedule timers after the menu frame pump stops.
  extern void HL2SB_MenuShutdownTimers( lua_State *state );
  HL2SB_MenuShutdownTimers( LGameUI );
  HL2SB_CancelLuaHTTP( LGameUI );
  lua_close(LGameUI);

  // HL2SB (2026-10-01): 置空全局指针，与 luasrc_shutdown() 对 L 的处理同款。
  // 引擎关机时 vgui 拆面板树发生在本函数之后，GameUI 派生面板的析构函数
  // （HL2SB_LuaPanelUnref）靠"缓存指针 == 存活全局状态"判定能不能 unref；
  // 不置空则关闭后的指针仍匹配，unref 会打进已释放的 lua_State
  // （luaL_unref -> lua_rawgeti，2026-10-01 插件管理器退出崩溃）。
  LGameUI = NULL;
}
#endif

//-----------------------------------------------------------------------------
// HL2SB: Lua panic handler.
//
// When Lua raises an error and there is NO protected call on the stack,
// luaD_throw() calls g->panic(L).  If no panic function is installed it calls
// abort() -- and on x64 UCRT abort() ends in __fastfail (int 29h).  That is a
// kernel fast-fail: SEH, vectored handlers and even a SIGABRT handler installed
// later in the process never get a chance, so the game simply vanishes with no
// dump (this was the project's dominant crash mode: 26 events, client.dll).
//
// Installing a panic function turns that whole class into a readable report:
// the real error message plus a Lua traceback, written to the console log and
// to hl2sb_lua_panic.log.
//
// Returning from a panic function is undefined behaviour in Lua, so we report
// and then exit; the process is already unusable at that point.
//-----------------------------------------------------------------------------
//-----------------------------------------------------------------------------
// HL2SB: the one place a Lua error is printed.
//
// GMod shows Lua errors in RED, and a plain Warning is easy to lose in a
// scrolling console.  BOTH sinks on purpose: ConColorMsg is what colours the
// console line, Warning is the channel this fork's diagnosis has always been read
// from (it lands in engine.log).  A duplicated line is a far smaller problem than
// a missing one.
//
// Level 0 rather than the ConColorMsg( Color&, ... ) overload: that one gates on
// the "console" spew group at level 1, and IsSpewActive() answers from m_Level,
// whose default is 0 -- so it would drop every Lua error, console and log alike.
//-----------------------------------------------------------------------------

// HL2SB: the Lua log collector.  When hl2sb_lua_log is on, EVERY message that
// goes through luasrc_Lua{Error,Warn,Info}Msg lands in hl2sb_lua.log next to
// ds_debug.log -- one file holding the whole session's Lua activity, instead of
// thousands of console lines mixed with engine spam.  Appends per line (the
// volume is modest and this survives crashes without a close hook).
// HL2SB: FCVAR_CLIENTDLL is not decoration here -- luamanager.cpp is compiled
// into BOTH dlls, and without it the engine rejects the server-side twin with
//     Parent Cvar in server.dll not allowed (hl2sb_lua_log)
// on every start.  The flag is what tells it the cvar belongs to the client.
static ConVar hl2sb_lua_log( "hl2sb_lua_log", "1", FCVAR_ARCHIVE | FCVAR_CLIENTDLL,
	"Write all Lua console output (errors/warnings/diagnostics) to hl2sb_lua.log" );
static ConVar hl2sb_lua_log_colors( "hl2sb_lua_log_colors", "0", FCVAR_ARCHIVE | FCVAR_CLIENTDLL,
	"Prefix each hl2sb_lua.log line with [E]/[W]/[I] severity markers" );
// HL2SB (sbrust): GMod's Lua log entries carry the standard Source log prefix
// ("L MM/DD/YYYY - HH:MM:SS: " -- what the engine prints into console.log and
// what lua_log_cl/sv write into lua_errors_client/server.txt).  The fork's log
// is the primary diagnostic channel, so timestamps default ON here; 0 restores
// the bare GMod-less format.
static ConVar hl2sb_lua_log_timestamp( "hl2sb_lua_log_timestamp", "1", FCVAR_ARCHIVE | FCVAR_CLIENTDLL,
	"Prefix each hl2sb_lua.log entry with a \"L MM/DD/YYYY - HH:MM:SS:\" timestamp" );
// HL2SB: GMod's own log switches (2026-09-20).  GMod defaults these to 0; we
// default to 1 so the fork's debugging workflow (hl2sb_lua.log is the primary
// diagnostic channel) does not silently change.  They gate per-realm, on top of
// the hl2sb_lua_log master switch.
#ifdef CLIENT_DLL
static ConVar lua_log_cl( "lua_log_cl", "1", FCVAR_ARCHIVE | FCVAR_CLIENTDLL,
	"Log client Lua messages to hl2sb_lua.log (GMod-parity name)" );
#else
static ConVar lua_log_sv( "lua_log_sv", "1", FCVAR_ARCHIVE,
	"Log server Lua messages to hl2sb_lua.log (GMod-parity name)" );
#endif

// HL2SB (sbrust): GMod 的 lua_showerrors_cl / lua_showerrors_sv（默认 1，与
// GMod 一致；置 0 时 Lua 错误不再刷控制台，但 hl2sb_lua.log 照常落盘 -- 本分叉
// 的诊断主通道不随 GMod 开关消失）。实现为 ConVar：`lua_showerrors_cl 0` 与
// GMod 的开关语义一致，console 补全里也和 GMod 一样出现在 lua_ 族里。
#ifdef CLIENT_DLL
static ConVar lua_showerrors_cl( "lua_showerrors_cl", "1", FCVAR_ARCHIVE | FCVAR_CLIENTDLL,
	"Show Clientside Lua errors in the console (GMod-parity name)" );
#else
static ConVar lua_showerrors_sv( "lua_showerrors_sv", "1", FCVAR_ARCHIVE,
	"Show Serverside Lua errors in the console (GMod-parity name)" );
#endif

static const char *s_pszLuaLogFile = "hl2sb_lua.log";

void luasrc_LuaLogToFile( const char *pszText, char cSeverity )
{
	if ( !hl2sb_lua_log.GetBool() || !g_pFullFileSystem || pszText == NULL )
		return;
#ifdef CLIENT_DLL
	if ( !lua_log_cl.GetBool() )
		return;
#else
	if ( !lua_log_sv.GetBool() )
		return;
#endif

	char szLine[ 2048 ];
	int nLen = Q_strlen( pszText );
	while ( nLen > 0 && ( pszText[ nLen - 1 ] == '\n' || pszText[ nLen - 1 ] == '\r' ) )
		--nLen;
	if ( nLen >= (int)sizeof( szLine ) )
		nLen = sizeof( szLine ) - 1;

	if ( hl2sb_lua_log_colors.GetBool() )
		Q_snprintf( szLine, sizeof( szLine ), "[%c] %.*s", cSeverity, nLen, pszText );
	else
		Q_snprintf( szLine, sizeof( szLine ), "%.*s", nLen, pszText );

	// HL2SB (sbrust): entry-level Source log timestamp ("L MM/DD/YYYY - HH:MM:SS:"),
	// same shape the engine gives console.log lines and GMod gives its Lua error
	// log entries.  The prefix marks the ENTRY head only -- a message that embeds
	// its own newlines (error + traceback) keeps those lines bare, which is also
	// how GMod's "[ERROR] ..." block sits under its timestamped head.
	char szStamped[ sizeof( szLine ) + 40 ];
	const char *pszOut = szLine;
	if ( hl2sb_lua_log_timestamp.GetBool() )
	{
		time_t now = time( NULL );
		struct tm today;
#ifdef _WIN32
		localtime_s( &today, &now );
#else
		localtime_r( &now, &today );
#endif
		Q_snprintf( szStamped, sizeof( szStamped ), "L %02i/%02i/%04i - %02i:%02i:%02i: %s",
			today.tm_mon + 1, today.tm_mday, 1900 + today.tm_year,
			today.tm_hour, today.tm_min, today.tm_sec, szLine );
		pszOut = szStamped;
	}

	FileHandle_t fh = g_pFullFileSystem->Open( s_pszLuaLogFile, "at", "MOD" );
	if ( fh == FILESYSTEM_INVALID_HANDLE )
		return;
	g_pFullFileSystem->FPrintf( fh, "%s\n", pszOut );
	g_pFullFileSystem->Close( fh );
}

static void HL2SB_LuaConsoleError( const char *pszText, bool bNewline, bool bFullError = false )
{
	if ( pszText == NULL )
		return;

	const char *pszMessage = pszText;
	if ( !Q_strnicmp( pszMessage, "[ERROR] ", 8 ) )
		pszMessage += 8;
	if ( bFullError )
	{
#ifdef CLIENT_DLL
		const Color clrError( 255, 241, 122, 255 );
#else
		const Color clrError( 156, 241, 255, 255 );
#endif
		const int nTextLength = Q_strlen( pszMessage );
		const bool bAppendNewline = bNewline && ( nTextLength == 0 || pszMessage[ nTextLength - 1 ] != '\n' );
		ConColorMsg( 0, clrError, "[ERROR] %s%s", pszMessage, bAppendNewline ? "\n" : "" );
		return;
	}
	const char *pszLineEnd = strchr( pszMessage, '\n' );
	const int nLineLength = pszLineEnd ? (int)( pszLineEnd - pszMessage ) : Q_strlen( pszMessage );

#ifdef CLIENT_DLL
	const Color clrRealm( 185, 174, 88, 255 );
#else
	const Color clrRealm( 113, 174, 185, 255 );
#endif
	ConColorMsg( 0, clrRealm, "[ERROR] %.*s", nLineLength, pszMessage );

	if ( pszLineEnd != NULL )
	{
		Msg( "\n%s", pszLineEnd + 1 );
		const int nTextLength = Q_strlen( pszText );
		if ( bNewline && nTextLength > 0 && pszText[ nTextLength - 1 ] != '\n' )
			Msg( "\n" );
	}
	else if ( bNewline )
	{
		Msg( "\n" );
	}
}

// HL2SB: ONE console write per message.  These helpers used to print twice --
// ConColorMsg for the colour and Warning/Msg for the engine log -- and the
// console showed every Lua line doubled.  The file channel is hl2sb_lua.log
// (luasrc_LuaLogToFile below), so the plain write is gone.
LUA_API void luasrc_LuaErrorMsg (const char *pszText)
{
	if ( pszText == NULL )
		return;

	// HL2SB (2026-09-23): a broken effect errors EVERY frame - nuke_effect_air
	// alone produced 4174 identical lines in one session (the console flood AND
	// a real per-frame cost: the traceback above this call is rebuilt each
	// time).  Collapse identical repeats: print the first three, then one
	// "(repeated N times)" banner every 200th.  A different message resets the
	// counter, so interleaved errors still all get through.
	static char s_szLastErr[512] = "";
	static int  s_nRepeats = 0;
	if ( s_szLastErr[0] != '\0' &&
	     Q_strnicmp( pszText, s_szLastErr, sizeof( s_szLastErr ) - 1 ) == 0 )
	{
		++s_nRepeats;
		if ( s_nRepeats > 3 && ( s_nRepeats % 200 ) != 0 )
			return;
		char szCollapsed[ 768 ];
		Q_snprintf( szCollapsed, sizeof( szCollapsed ), "%s  (repeated %d times)",
			pszText, s_nRepeats );
		pszText = szCollapsed;
	}
	else
	{
		Q_strncpy( s_szLastErr, pszText, sizeof( s_szLastErr ) );
		s_nRepeats = 1;
	}

	// GMod's error spam guard: at most five reported errors per second.  The
	// reference stops the flood rather than paying for a traceback and a log
	// line for every failure of a broken effect/hook, and a new window starts
	// when the wall clock crosses the next second.
	static double s_flSpamWindow = 0.0;
	static int    s_nSpamCount = 0;
	double flSpamNow = Plat_FloatTime();
	if ( s_flSpamWindow <= 0.0 || ( flSpamNow - s_flSpamWindow ) >= 1.0 )
	{
		s_flSpamWindow = flSpamNow;
		s_nSpamCount = 0;
	}
	if ( ++s_nSpamCount > 5 )
	{
		if ( s_nSpamCount == 6 )
			luasrc_LuaLogToFile( "[HL2SB] Lua error spam guard: more than 5 errors in one second, suppressing the rest of the window\n", 'E' );
		return;
	}


	// HL2SB (sbrust): GMod 的 lua_showerrors_cl/sv 开关 -- 置 0 只静音控制台，
	// hl2sb_lua.log 照常落盘（本分叉的诊断主通道不随 GMod 开关消失）。
#ifdef CLIENT_DLL
	if ( !lua_showerrors_cl.GetBool() )
	{
		luasrc_LuaLogToFile( pszText, 'E' );
		return;
	}
#else
	if ( !lua_showerrors_sv.GetBool() )
	{
		luasrc_LuaLogToFile( pszText, 'E' );
		return;
	}
#endif

	HL2SB_LuaConsoleError( pszText, true, true );
	luasrc_LuaLogToFile( pszText, 'E' );
}

// HL2SB: the warning half.  Orange, and it exists so "this script has no ENT.X"
// and "that lookup raised" do not read like an error that lost an entity -- they
// are the same sentence in two different colours.
LUA_API void luasrc_LuaWarnMsg (const char *pszText)
{
	if ( pszText == NULL )
		return;

	ConColorMsg( 0, Color( 255, 165, 0, 255 ), "%s\n", pszText );	// orange
	luasrc_LuaLogToFile( pszText, 'W' );
}

// HL2SB: the informational half (script loads, bind reports, folder summaries).
// GMod prints these in the console's default colour; here they additionally land
// in hl2sb_lua.log when the collector is on, so a whole session's Lua activity
// is one greppable file.
LUA_API void luasrc_LuaInfoMsg (const char *pszText)
{
	if ( pszText == NULL )
		return;

	Msg( "%s\n", pszText );
	luasrc_LuaLogToFile( pszText, 'I' );
}

//-----------------------------------------------------------------------------
// print, Msg and MsgN use the GMod realm's console color. Msg can continue a
// line without logging a separate entry; only the newline call logs it.
//-----------------------------------------------------------------------------
static Color LuaConsoleRealmColor( lua_State *state )
{
#ifdef CLIENT_DLL
	// The menu VM has its own registry, shared with its coroutines.
	if ( LGameUI && lua_topointer( state, LUA_REGISTRYINDEX ) == lua_topointer( LGameUI, LUA_REGISTRYINDEX ) )
		return Color( 120, 220, 100, 255 );
	return Color( 255, 241, 122, 255 );
#else
	return Color( 156, 241, 255, 255 );
#endif
}

LUA_API void luasrc_LuaConsoleMsg (lua_State *state, const char *pszText, char cSeverity, bool bNewline)
{
	if ( pszText == NULL )
		return;

	if ( cSeverity == 'I' )
		ConColorMsg( 0, LuaConsoleRealmColor( state ), "%s%s", pszText, bNewline ? "\n" : "" );
	else if ( cSeverity == 'E' )
		HL2SB_LuaConsoleError( pszText, bNewline );
	else
		ConColorMsg( 0, Color( 255, 165, 0, 255 ), "%s%s", pszText, bNewline ? "\n" : "" );

	// The console write above is the ONLY one (see luasrc_LuaErrorMsg).
	if ( bNewline )
		luasrc_LuaLogToFile( pszText, cSeverity );
}

//-----------------------------------------------------------------------------
// HL2SB (sbrust): MsgC 的颜色直通形态。GMod 的 MsgC( Color, ... ) 按 Color 参数
// 切换控制台颜色，文本分片不带换行地续在同行（与 Msg 半行机制同一通路）；
// 调用方 lua_MsgC 只把最后一段交给 hl2sb_lua.log，不额外插入控制台换行。
//-----------------------------------------------------------------------------
LUA_API void luasrc_LuaConsoleMsgColor (const char *pszText, const Color &clr, bool bLog)
{
	if ( pszText == NULL )
		return;

	ConColorMsg( 0, clr, "%s", pszText );

	if ( bLog )
		luasrc_LuaLogToFile( pszText, 'I' );
}

// HL2SB: the printf-style forms (see the declaration for why they exist here
// rather than at the call site).
LUA_API void luasrc_LuaErrorMsgF (const char *pszFormat, ...)
{
	char szBuffer[2048];

	va_list args;
	va_start( args, pszFormat );
	Q_vsnprintf( szBuffer, sizeof( szBuffer ), pszFormat, args );
	va_end( args );

	luasrc_LuaErrorMsg( szBuffer );
}

LUA_API void luasrc_LuaWarnMsgF (const char *pszFormat, ...)
{
	char szBuffer[2048];

	va_list args;
	va_start( args, pszFormat );
	Q_vsnprintf( szBuffer, sizeof( szBuffer ), pszFormat, args );
	va_end( args );

	luasrc_LuaWarnMsg( szBuffer );
}

LUA_API void luasrc_LuaInfoMsgF (const char *pszFormat, ...)
{
	char szBuffer[2048];

	va_list args;
	va_start( args, pszFormat );
	Q_vsnprintf( szBuffer, sizeof( szBuffer ), pszFormat, args );
	va_end( args );

	luasrc_LuaInfoMsg( szBuffer );
}

static int HL2SB_LuaPanic( lua_State *pL )
{
	char szPanicLine[ 512 ];
	const char *pszMsg = lua_tostring( pL, -1 );
	if ( !pszMsg )
		pszMsg = "(error object is not a string)";

	// HL2SB (2026-09-21): a pure-C panic ("attempt to index a string value"
	// out of lua_getfield/settable) carries no Lua frames, so the traceback is
	// empty and the message names nothing.  Walk the CallInfo chain ourselves
	// (C frames included) and dump the value-stack slot types - the slot types
	// show what the C code was actually indexing, and the level list names the
	// C function that was doing it.
	{
		lua_Debug ar;
		Q_snprintf( szPanicLine, sizeof( szPanicLine ), "[HL2SB] panic callchain:" );
		luasrc_LuaErrorMsg( szPanicLine );
		for ( int nLevel = 0; lua_getstack( pL, nLevel, &ar ); ++nLevel )
		{
			if ( !lua_getinfo( pL, "Snlf", &ar ) )
				break;
			Q_snprintf( szPanicLine, sizeof( szPanicLine ),
				"[HL2SB]   level %d: what=%s func=%s(%s) source=%s line=%d",
				nLevel, ar.what,
				ar.name ? ar.name : "(?)", ar.namewhat ? ar.namewhat : "",
				ar.short_src[0] ? ar.short_src : "?", ar.currentline );
			luasrc_LuaErrorMsg( szPanicLine );
			lua_pop( pL, 1 );	// lua_getinfo("f") pushed the function
			if ( nLevel >= 15 )
				break;
		}

		int nTop = lua_gettop( pL );
		int nFrom = ( nTop > 10 ) ? nTop - 10 : 1;
		for ( int i = nFrom; i <= nTop; ++i )
		{
			Q_snprintf( szPanicLine, sizeof( szPanicLine ),
				"[HL2SB]   stack[%d/%d] = %s", i, nTop, lua_typename( pL, lua_type( pL, i ) ) );
			luasrc_LuaErrorMsg( szPanicLine );
			// strings carry the answer: a stray init-time leftover names itself
			if ( lua_type( pL, i ) == LUA_TSTRING )
			{
				const char *pszVal = lua_tostring( pL, i );
				Q_snprintf( szPanicLine, sizeof( szPanicLine ),
					"[HL2SB]   stack[%d] = \"%s\"", i, pszVal ? pszVal : "?" );
				luasrc_LuaErrorMsg( szPanicLine );
			}
		}

		// which state are we panicking on?  The registration macros index the
		// GLOBAL L, and the menu state has its own stack - a mismatch shows up
		// as exactly this kind of bare-state panic.
		{
			const char *pszState = "OTHER/UNKNOWN";
#ifdef CLIENT_DLL
			if ( pL == L ) pszState = "L (game realm)";
			else if ( pL == LGameUI ) pszState = "LGameUI (menu realm)";
#else
			if ( pL == L ) pszState = "L (game realm)";
#endif
			Q_snprintf( szPanicLine, sizeof( szPanicLine ), "[HL2SB]   panic state = %s", pszState );
			luasrc_LuaErrorMsg( szPanicLine );

			// the enum-lib macros index _E at stack -2; if a late init step
			// overwrote the _E global with a non-table, END_LUA_SET_ENUM_LIB's
			// lua_setfield IS this panic.  Name it.
			lua_getglobal( pL, "_E" );
			Q_snprintf( szPanicLine, sizeof( szPanicLine ),
				"[HL2SB]   global _E = %s", lua_typename( pL, lua_type( pL, -1 ) ) );
			if ( lua_type( pL, -1 ) == LUA_TSTRING )
			{
				const char *pszVal = lua_tostring( pL, -1 );
				Q_snprintf( szPanicLine + Q_strlen( szPanicLine ),
					sizeof( szPanicLine ) - Q_strlen( szPanicLine ),
					" (\"%.120s\")", pszVal ? pszVal : "?" );
			}
			luasrc_LuaErrorMsg( szPanicLine );
			lua_pop( pL, 1 );
		}
	}

	// Traceback of where the unprotected error came from.
	//
	// HL2SB: level 0, NOT 1.  A panic function is not a frame on the CallInfo
	// chain -- it is called straight out of luaD_throw -- so level 1 skips the
	// TOPMOST frame, which is exactly the one that raised the error.  With 1 the
	// traceback came back as a bare "stack traceback:" and the log named no file,
	// which is why every one of these reports read as "attempt to call a nil
	// value" and nothing else.
	luaL_traceback( pL, pL, pszMsg, 0 );
	const char *pszTrace = lua_tostring( pL, -1 );

	luasrc_LuaErrorMsg( "\n[HL2SB] *** LUA PANIC - unprotected Lua error ***" );
	luasrc_LuaErrorMsg( pszTrace ? pszTrace : pszMsg );

	// The Lua traceback can still come back empty when the error was raised out of
	// a pure C chain -- no Lua frames at all -- so capture the NATIVE stack too.
	// Only the client has a SIGABRT handler that writes a minidump -- a panic on
	// the server otherwise left no usable information at all.  Printing the
	// addresses relative to this module's base makes them symbolizable with the
	// deployed PDB.
	//
	// __ImageBase is provided by the linker in every DLL, so this needs no
	// Windows headers (including <windows.h> here breaks the engine headers).
	// HL2SB: both __ImageBase and RtlCaptureStackBackTrace are MSVC/Windows-only
	// (gcc: "'__ImageBase' was not declared in this scope"), so the block is
	// guarded; on Linux/Android the SIGSEGV/SIGABRT handler in
	// hl2sb_crash_handler.cpp already writes the native stack to engine.log.
#ifdef _WIN32
	{
		void *pStack[ 64 ];
		unsigned short nFrames = RtlCaptureStackBackTrace( 1, 64, pStack, NULL );
		const unsigned char *pBase = &__ImageBase;

		char szStackLine[ 128 ];
		Q_snprintf( szStackLine, sizeof( szStackLine ),
			"[HL2SB] native stack (%u frames), module base %p:", nFrames, pBase );
		Msg( "%s\n", szStackLine );
		luasrc_LuaLogToFile( szStackLine, 'E' );
		for ( unsigned short i = 0; i < nFrames; i++ )
		{
			Q_snprintf( szStackLine, sizeof( szStackLine ),
				"[HL2SB]   %02u: base+0x%llX  (%p)", i,
				(unsigned long long)( (const unsigned char *)pStack[ i ] - pBase ), pStack[ i ] );
			Msg( "%s\n", szStackLine );
			luasrc_LuaLogToFile( szStackLine, 'E' );
		}

		if ( FILE *fp = fopen( "hl2sb_lua_panic.log", "a" ) )
		{
			fprintf( fp, "native stack, module base %p\n", pBase );
			for ( unsigned short i = 0; i < nFrames; i++ )
				fprintf( fp, "  %02u: base+0x%llX\n", i,
				         (unsigned long long)( (const unsigned char *)pStack[ i ] - pBase ) );
			fflush( fp );
			fclose( fp );
		}
	}
#else
	Msg( "[HL2SB] native stack: see the [HL2SB] crash block in engine.log\n" );
#endif

	if ( FILE *fp = fopen( "hl2sb_lua_panic.log", "a" ) )
	{
		fprintf( fp, "\n=== HL2SB Lua panic ===\n%s\n=== End ===\n", pszTrace ? pszTrace : pszMsg );
		fflush( fp );
		fclose( fp );
	}

#ifdef _WIN32
	{
		char szBox[ 1024 ];
		Q_snprintf( szBox, sizeof( szBox ),
			"HL2SB: unprotected Lua error (would have been a silent abort).\n\n%s\n\n"
			"Full traceback: hl2sb_lua_panic.log and the console log.", pszMsg );
		MessageBoxA( NULL, szBox, "HL2SB Lua Error", HL2SB_MB_OK | HL2SB_MB_ICONERROR );
	}
#endif

	// Do NOT return into Lua -- the stack is unusable.
	//
	// abort() rather than _exit(): the Lua-side traceback above is usually empty
	// (the CallInfo chain is already unwound by the time the panic runs), so the
	// only way to see WHERE this came from is the NATIVE stack.  abort() reaches
	// the SIGABRT handler in hl2sb_crash_handler.cpp, which captures that stack
	// and writes a minidump.
	abort();
	return 0;
}

static int HL2SB_LoadBootstrapModule( lua_State *state, const char *filename, const char *name );

void luasrc_init (void) {
  if (g_bLuaInitialized)
	  return;
  g_bLuaInitialized = true;

  // Start the script-preparation workers with the state: every loader below
  // goes through HL2SB_LoadLuaFile, which consumes their buffers.
  LuaPrepare_Init();

  // HL2SB: session marker for the Lua log collector - every state init starts
  // one of these (state init happens per level load and per realm).
  {
    char szBanner[ 128 ];
    Q_snprintf( szBanner, sizeof( szBanner ),
      "=== Lua log session (state init, %s) ===",
#ifdef CLIENT_DLL
      "client"
#else
      "server"
#endif
    );
    luasrc_LuaLogToFile( szBanner, 'I' );
  }

  L = lua_open();

  // HL2SB (2026-10-19): timer records keep luaL_ref() indices into the registry
  // of the state that created them, and this fork rebuilds the state on every
  // level load.  Anything left over from the previous state would resolve to an
  // unrelated object here (the "attempt to call a table value" under
  // "Timer Failed! [Simple][...]" on map changes).  Must run AFTER L exists and
  // BEFORE any script can register a new timer; it does not touch L.
  HL2SB_TimerResetForNewState( L );

  // HL2SB: without this, any unprotected Lua error kills the process via
  // __fastfail before any of our crash handling can run.  See above.
  lua_atpanic( L, HL2SB_LuaPanic );

  luaL_openlibs(L);
  base_open(L);
//  not now
//  lcf_open(L);

  // Andrew; Someone set us up the path for great justice
  luasrc_setmodulepaths(L);

  luasrc_openlibs(L);

  // Original dispatch modules capture the type helpers when first loaded.
  if ( HL2SB_LoadBootstrapModule( L, LUA_ROOT "/includes/util.lua", "util.lua" ) != 0 ||
       HL2SB_LoadBootstrapModule( L, LUA_PATH_MODULES "/hook.lua", "hook.lua" ) != 0 )
    luasrc_LuaWarnMsgF( "HL2SB: shared Lua prerequisites failed to load\n" );

#ifdef CLIENT_DLL
  HL2SB_RegisterClipboardGlobal( L );
  HL2SB_OpenWorkshopLibrary( L );
#endif

  // HL2SB (2026-09-21): the error collector's globals in the GAME realms too --
  // hook.lua reports failed hook callbacks through hl2sb_reportluaerror, and
  // the in-game state is where those errors happen.  (The menu window reads the
  // client.dll collector; a server-side copy exists for symmetry but is not
  // visible to the menu - see the collector comment above.)
  HL2SB_LuaRegisterErrorCollector(L);

  // HL2SB: gameevent.Listen() needs an engine-side listener; it lives as long as the
  // state does (Experiment: Source does the same in their Lua init).
  InitializeLuaGameEventHandler(L);

  Msg( "Lua initialized (" LUA_VERSION ")\n" );
}

static CAmmoDef *s_pLuaAmmoDef;
static CUtlVector<Ammo_t> s_LuaAmmoBaseline;

static void ResetLuaAmmoTypes()
{
  if (!s_pLuaAmmoDef)
    return;

  const int baselineCount = s_LuaAmmoBaseline.Count();
  for (int i = baselineCount; i < s_pLuaAmmoDef->m_nAmmoIndex; ++i)
  {
    Ammo_t &ammo = s_pLuaAmmoDef->m_AmmoType[i];
    delete[] ammo.pName;
    V_memset( &ammo, 0, sizeof( ammo ) );
  }
  for (int i = 1; i < baselineCount; ++i)
    s_pLuaAmmoDef->m_AmmoType[i] = s_LuaAmmoBaseline[i];
  s_pLuaAmmoDef->m_nAmmoIndex = baselineCount;
  s_LuaAmmoBaseline.RemoveAll();
  s_pLuaAmmoDef = NULL;
}

void luasrc_shutdown (void) {
  if (!g_bLuaInitialized)
	  return;

  g_bLuaInitialized = false;

  // The prepare workers only touch the engine filesystem, but they must not
  // outlive the Lua state that asked for their buffers.
  LuaPrepare_Shutdown();

#if defined( CLIENT_DLL ) && !defined( NO_STEAM )
  s_LuaWorkshopRequests.Clear( L );
#endif

  // HL2SB (2026-10-08): GM:ShutDown() - GMod raises it when the Lua state is
  // about to go away (map change, quit), before anything is torn down, so
  // gamemode code can persist state.  Fired first here: every database the
  // hooks touch is still live.
  BEGIN_LUA_CALL_HOOK( "ShutDown" );
  END_LUA_CALL_HOOK( 0, 0 );

  filesystem->RemoveSearchPath( contentSearchPath, "MOD" );
  filesystem->RemoveSearchPath( baseContentSearchPath, "MOD" );
  filesystem->RemoveSearchPath( contentSearchPath, "GAME" );
  filesystem->RemoveSearchPath( baseContentSearchPath, "GAME" );
  contentSearchPath[0] = '\0';
  baseContentSearchPath[0] = '\0';

  ResetConCommandDatabase();

  RemoveGlobalChangeCallbacks();
  ResetConVarDatabase();

#ifndef CLIENT_DLL
  ResetTriggerFactoryDatabase();
#endif
  ResetEntityFactoryDatabase();
#ifndef CLIENT_DLL
  // The client clears its shared scripted entity and weapon factories above.
  ResetWeaponFactoryDatabase();
#endif

  ShutdownLuaGameEventHandler(L);

  // HL2SB: the net.Receive table holds luaL_ref() registry indices into THIS
  // state.  Drop them before the state goes away, or a LuaNet message that
  // arrives during the level transition is dispatched against stale indices in
  // the next state (that abort was the client.dll crash).
  luasrc_net_reset();

  // HL2SB (2026-09-21): same for the engine timer registry
  // (game/shared/lua/ltimer.cpp) -- timer callbacks are luaL_ref()s into the
  // dying state.
  HL2SB_TimerShutdown();

  // HL2SB (2026-10-13): the resource once-cache is process-scoped but the
  // engine precaches it gates are rebuilt every level -- without this the
  // first map that asked for a sound/trail was the only one that ever got it
  // ("SV_StartSound: weapons/nyan/nyan_loop.wav not precached" on every later
  // map, the nyan gun silent for the rest of the process).
  HL2SB_PrecacheOnceFlushForNewLevel();

  extern void HL2SB_ClearCustomCollisionChecks();
  HL2SB_ClearCustomCollisionChecks();

//  lcf_close(L);
  // HL2SB (sbrust): GMod 的 gmod13_close 生命周期 -- 同菜单态。
  HL2SB_RunBinaryModuleCloses( L );
#ifdef CLIENT_DLL
  // HL2SB (2026-10-13): GMod deletes a state's panels together with the state
  // (panel userdata is a GC subject -- __gc on the Lua class metatable).  The
  // client state closes on every level load, so mark every panel this state
  // created for vgui deletion BEFORE lua_close(): panels parented to surviving
  // vgui subtrees (the HUD viewport -- the voice indicator list is the live
  // case) would otherwise outlive the map holding a freed lua_State and crash
  // the loading screen's Think traverse.  MarkForDeletion is deferred; the
  // actual teardown runs on the next vgui frame, by which time the destructor
  // unref is live-state gated and skips.  Must stay above lua_close(L).
  HL2SB_LuaPanelsDeleteForState( L );
#endif
  extern void HL2SB_CleanupShutdown( lua_State *state );
  HL2SB_CleanupShutdown( L );
#ifdef CLIENT_DLL
  // LevelShutdown and ShutDown hooks may queue new async sound loads.
  // Drain their registry references while the old VM is still live.
  HL2SB_AudioLevelShutdown();
  HL2SB_WorkshopCancelPreviewDownloads( L );
#endif
  HL2SB_CancelLuaHTTP( L );
  lua_close(L);
  ResetLuaAmmoTypes();

  // HL2SB: ported from Experiment: Source.  luaopen_ACTIVITY owns the activity
  // list under the Lua SDK (see the LUA_SDK branch of REGISTER_SHARED_ACTIVITY in
  // activitylist.h and the calls guarded out of c_world.cpp / world.cpp), so it is
  // released here together with the state that filled _E.ACTIVITY rather than per
  // level.  Without this, a shutdown/init cycle would register all ~700 ACT_* a
  // second time and report a shared activity collision for each one.
  ActivityList_Free();

  // Clear the global state pointer: entities are destroyed after Lua shuts
  // down (C_World / C_BaseEntity destructors run from CHLClient::Shutdown),
  // and their lua_unref( L, m_nTableReference ) would otherwise dereference
  // a freed lua_State and crash on exit.
  L = NULL;
}

/*
** HL2SB: report a Lua error to the console *and* to scripts.
**
** Every error that reaches here used to go to Warning() alone, so a mod could
** only see it by reading the console -- GMod instead shows it in-game and lets
** addons hook it.  The hook is "LuaError( message, traceback )"; a re-entrancy
** guard keeps a broken error handler from recursing into itself.
*/
static bool g_bReportingLuaError = false;

// ============================================================================
// HL2SB (2026-09-21): the process-wide Lua error collector.
//
// GMod groups every Lua error by the addon that raised it and keeps the list
// alive in its menu, across map changes.  A Lua-side collector cannot do that
// here: the client state is torn down on every level load (losing what it
// collected), and the menu state never sees client-realm errors at all.  So
// the collection happens HERE, in C, next to the one place an error becomes
// visible (luasrc_report_error), and the menu reads it through globals
// registered by HL2SB_LuaRegisterErrorCollector (called for LGameUI):
//
//   hl2sb_getluaerrors()   -> { { addon=, total=, items={ {msg=, count=, traceback=} } }, ... }
//   hl2sb_clearluaerrors() -> nil
//   hl2sb_luaerrorcount()  -> number   (total errors seen, for cheap polling)
//   hl2sb_setclipboardtext( text )     (the menu realm has no system library)
//
// The client folds listen-server diagnostics into its own history through a
// process-local queue in lua_shared. Dedicated servers keep their local logs.
// ============================================================================

struct HL2SB_LuaErrorItem_t
{
	CUtlString m_msg;        // first line of the error message (the list text)
	CUtlString m_traceback;  // full traceback of the FIRST occurrence
	HL2SBLuaErrorRealm m_realm;
	int        m_count;      // how many times this exact message repeated
};

struct HL2SB_LuaErrorGroup_t
{
	CUtlString m_addon;      // addon folder name, or "Other"
	CUtlVector<HL2SB_LuaErrorItem_t> m_items;
	int m_total;             // all errors in this group, counted or dropped
};

static CUtlVector<HL2SB_LuaErrorGroup_t> g_HL2SBLuaErrors;

// Limits: the viewer is for triage, not an archive.  Anything past these is
// still counted (m_total / m_count) but its text is dropped.
static const int HL2SB_LUAERR_MAX_GROUPS      = 32;
static const int HL2SB_LUAERR_MAX_ITEMS_GROUP = 16;
static const int HL2SB_LUAERR_MAX_MSG         = 512;
static const int HL2SB_LUAERR_MAX_TRACEBACK   = 2048;

static const char *HL2SB_ErrorRealmName( HL2SBLuaErrorRealm realm )
{
	switch ( realm )
	{
	case HL2SB_LUA_ERROR_MENU: return "menu";
	case HL2SB_LUA_ERROR_SERVER: return "server";
	default: return "client";
	}
}

#ifdef CLIENT_DLL
static char s_MenuErrorRegistryKey;

static bool HL2SB_IsMenuErrorState( lua_State *state )
{
	if ( state == LGameUI )
		return true;
	if ( state == L || !lua_checkstack( state, 1 ) )
		return false;
	lua_pushlightuserdata( state, &s_MenuErrorRegistryKey );
	lua_rawget( state, LUA_REGISTRYINDEX );
	const bool menu = lua_toboolean( state, -1 ) != 0;
	lua_pop( state, 1 );
	return menu;
}
#endif

static HL2SBLuaErrorRealm HL2SB_GetErrorRealm( lua_State *state )
{
#ifdef CLIENT_DLL
	if ( HL2SB_IsMenuErrorState( state ) )
		return HL2SB_LUA_ERROR_MENU;
	return HL2SB_LUA_ERROR_CLIENT;
#else
	return HL2SB_LUA_ERROR_SERVER;
#endif
}

// Attribute the first identifiable script frame without changing the stack
// names delivered to Lua. Virtual paths resolve through the active MOD mount.
extern bool HL2SB_LocalGameRelativePath( const char *absolute, char *relative, size_t capacity );

static void HL2SB_ErrorAddonFromTraceback( const char *pszTraceback, char *pszOut, size_t outLen )
{
	Q_strncpy( pszOut, "Other", outLen );
	if ( !pszTraceback )
		return;

	for ( const char *line = pszTraceback; line && *line; )
	{
		while ( *line == '\t' || *line == ' ' || *line == '@' )
			++line;
		const char *newline = strchr( line, '\n' );
		const char *addon = line;
		while ( ( addon = Q_stristr( addon, "addons" ) ) && ( !newline || addon < newline ) )
		{
			addon += 6;
			if ( *addon != '/' && *addon != '\\' )
				continue;
			++addon;
			const size_t length = strcspn( addon, "/\\\r\n\t" );
			if ( length > 0 && length < outLen && ( addon[length] == '/' || addon[length] == '\\' ) )
			{
				V_strncpy( pszOut, addon, length + 1 );
				return;
			}
		}

		const char *extension = Q_stristr( line, ".lua:" );
		if ( filesystem && extension && ( !newline || extension < newline ) &&
			extension[5] >= '0' && extension[5] <= '9' &&
			( !V_strnicmp( line, "lua/", 4 ) || !V_strnicmp( line, "gamemodes/", 10 ) ) )
		{
			const size_t length = extension + 4 - line;
			char filename[MAX_PATH], fullPath[MAX_PATH], fromGame[MAX_PATH];
			if ( length < sizeof( filename ) )
			{
				V_memcpy( filename, line, length );
				filename[length] = '\0';
				if ( filesystem->RelativePathToFullPath( filename, "MOD", fullPath, sizeof( fullPath ) ) &&
					HL2SB_LocalGameRelativePath( fullPath, fromGame, sizeof( fromGame ) ) &&
					!V_strnicmp( fromGame, "addons/", 7 ) )
				{
					const char *name = fromGame + 7;
					const char *end = strchr( name, '/' );
					if ( end && end != name && size_t( end - name ) < outLen )
					{
						V_strncpy( pszOut, name, end - name + 1 );
						return;
					}
				}
			}
		}
		line = newline ? newline + 1 : NULL;
	}
}

static bool HL2SB_StoreLuaError( HL2SBLuaErrorRealm realm, const char *pszError, const char *pszTraceback )
{
	if ( !pszError )
		pszError = "(no error message)";

	char szAddon[128];
	HL2SB_ErrorAddonFromTraceback( pszTraceback, szAddon, sizeof( szAddon ) );

	// The list shows one line per error; the traceback keeps the full report.
	char szMsg[ HL2SB_LUAERR_MAX_MSG ];
	Q_strncpy( szMsg, pszError, sizeof( szMsg ) );
	szMsg[ sizeof( szMsg ) - 1 ] = '\0';
	char *pszNL = strchr( szMsg, '\n' );
	if ( pszNL )
		*pszNL = '\0';

	char szTrace[ HL2SB_LUAERR_MAX_TRACEBACK ];
	Q_strncpy( szTrace, pszTraceback ? pszTraceback : "", sizeof( szTrace ) );
	szTrace[ sizeof( szTrace ) - 1 ] = '\0';

	HL2SB_LuaErrorGroup_t *pGroup = NULL;
	for ( int i = 0; i < g_HL2SBLuaErrors.Count(); ++i )
	{
		if ( Q_stricmp( g_HL2SBLuaErrors[i].m_addon, szAddon ) == 0 )
		{
			pGroup = &g_HL2SBLuaErrors[i];
			break;
		}
	}
	if ( !pGroup )
	{
		if ( g_HL2SBLuaErrors.Count() >= HL2SB_LUAERR_MAX_GROUPS )
			return false;
		int idx = g_HL2SBLuaErrors.AddToTail();
		g_HL2SBLuaErrors[idx].m_addon = szAddon;
		g_HL2SBLuaErrors[idx].m_total = 0;
		pGroup = &g_HL2SBLuaErrors[idx];
	}

	pGroup->m_total++;

	for ( int i = 0; i < pGroup->m_items.Count(); ++i )
	{
		auto &item = pGroup->m_items[i];
		if ( item.m_realm == realm && !Q_strcmp( item.m_msg, szMsg ) && !Q_strcmp( item.m_traceback, szTrace ) )
		{
			++item.m_count;
			return true;
		}
	}

	if ( pGroup->m_items.Count() >= HL2SB_LUAERR_MAX_ITEMS_GROUP )
		return false;

	int idx = pGroup->m_items.AddToTail();
	pGroup->m_items[idx].m_msg = szMsg;
	pGroup->m_items[idx].m_traceback = szTrace;
	pGroup->m_items[idx].m_realm = realm;
	pGroup->m_items[idx].m_count = 1;
	return true;
}

static void HL2SB_RecordLuaError( lua_State *state, const char *error, const char *traceback )
{
	const HL2SBLuaErrorRealm realm = HL2SB_GetErrorRealm( state );
	const char *message = error ? error : "(no error message)";
	if ( !HL2SB_StoreLuaError( realm, message, traceback ) )
		return;
#ifndef CLIENT_DLL
	if ( !engine || engine->IsDedicatedServer() )
		return;
#endif
	HL2SB_QueueLocalLuaError( realm, message, traceback );
}

static int HL2SB_LuaGetErrors( lua_State *L )
{
	lua_newtable( L );
	for ( int g = 0; g < g_HL2SBLuaErrors.Count(); ++g )
	{
		HL2SB_LuaErrorGroup_t &grp = g_HL2SBLuaErrors[g];

		lua_newtable( L );  // group

		lua_pushstring( L, grp.m_addon );
		lua_setfield( L, -2, "addon" );

		lua_pushinteger( L, grp.m_total );
		lua_setfield( L, -2, "total" );

		lua_newtable( L );  // items
		for ( int i = 0; i < grp.m_items.Count(); ++i )
		{
			lua_newtable( L );
			lua_pushstring( L, grp.m_items[i].m_msg );
			lua_setfield( L, -2, "msg" );
			lua_pushstring( L, grp.m_items[i].m_traceback );
			lua_setfield( L, -2, "traceback" );
			lua_pushinteger( L, grp.m_items[i].m_count );
			lua_setfield( L, -2, "count" );
			lua_pushstring( L, HL2SB_ErrorRealmName( grp.m_items[i].m_realm ) );
			lua_setfield( L, -2, "realm" );
			lua_rawseti( L, -2, i + 1 );
		}
		lua_setfield( L, -2, "items" );

		lua_rawseti( L, -2, g + 1 );
	}
	return 1;
}

static int HL2SB_LuaClearErrors( lua_State * )
{
	g_HL2SBLuaErrors.RemoveAll();
	return 0;
}

static int HL2SB_LuaErrorCount( lua_State *L )
{
	int n = 0;
	for ( int g = 0; g < g_HL2SBLuaErrors.Count(); ++g )
		n += g_HL2SBLuaErrors[g].m_total;
	lua_pushinteger( L, n );
	return 1;
}

static int HL2SB_LuaSetClipboardText( lua_State *L )
{
	size_t len = 0;
	const char *pszText = luaL_checklstring( L, 1, &len );
	if ( pszText && len > 0 )
		vgui::system()->SetClipboardText( pszText, (int)len );
	return 0;
}

// HL2SB: Lua-side report path into the collector.  luasrc_report_error only
// sees dofile/dostring-level errors; the ones caught INSIDE Lua (hook.Call's
// pcall in hook.lua, engine timers, ErrorNoHalt) printed and vanished.  hook.lua
// calls this global with ( message, traceback ) on every failed callback.
static int HL2SB_LuaReportError( lua_State *L )
{
	size_t lenMsg = 0, lenTrace = 0;
	const char *pszMsg = luaL_checklstring( L, 1, &lenMsg );
	const char *pszTrace = ( lua_isstring( L, 2 ) ) ? lua_tolstring( L, 2, &lenTrace ) : NULL;

	// HL2SB: this is the Lua-side report path -- hook.lua calls it with the
	// message and traceback after a hook callback or gamemode method threw
	// inside xpcall.  Route it through the same dispatcher the C path uses so
	// those errors also fire OnLuaError (and so the
	// in-game notification shows hook crashes too, as GMod does).  The console
	// text was already printed by hook.lua's Warning, so no print here.
	HL2SB_DispatchLuaErrorHooks( L, pszMsg, pszTrace );
	return 0;
}

// GMod's OnLuaError passes a `stack` argument: an array of call-stack frames,
// each a table { File = <chunk>, Line = <number>, Function = <name> } (the
// field names are the ones the reference dispatcher writes).  We already build
// a traceback string for the LuaError hook, so this re-parses that string into
// the table shape scripts expect.  Frames are the tab-indented lines; the two
// non-indented leading lines (the message and "stack traceback:") are not
// frames.
static void HL2SB_PushErrorStackLua( lua_State *L, const char *pszTraceback )
{
	lua_newtable( L );
	if ( !pszTraceback )
		return;

	int iFrame = 0;
	const char *p = pszTraceback;
	while ( p && *p && iFrame < 16 )
	{
		const char *pEol = strchr( p, '\n' );
		size_t nLen = pEol ? (size_t)( pEol - p ) : strlen( p );

		// Only tab-indented lines are frames (reference behavior of the
		// standard traceback formatter).
		if ( *p != '\t' )
		{
			p = pEol ? pEol + 1 : NULL;
			continue;
		}

		const char *pLine = p;
		const char *pEnd = p + nLen;
		while ( pLine < pEnd && ( *pLine == ' ' || *pLine == '\t' ) )
			++pLine;

		char szFile[256] = { 0 };
		char szFunc[256] = { 0 };
		int  iLineNo = -1;

		// "location: in function 'name'" -- the tail after ": in " is the
		// function label; the part before it is "<chunk>:<line>".
		const char *pIn = Q_stristr( pLine, ": in " );
		if ( pIn && pIn + 5 > pEnd )
			pIn = NULL;
		const char *pLocEnd = pIn ? pIn : pEnd;

		char szLoc[300];
		size_t nLoc = (size_t)( pLocEnd - pLine );
		if ( nLoc >= sizeof( szLoc ) )
			nLoc = sizeof( szLoc ) - 1;
		memcpy( szLoc, pLine, nLoc );
		szLoc[ nLoc ] = '\0';

		char *pColon = strrchr( szLoc, ':' );
		if ( pColon )
		{
			char *lineEnd = NULL;
			const long line = strtol( pColon + 1, &lineEnd, 10 );
			if ( lineEnd != pColon + 1 && *lineEnd == '\0' )
				iLineNo = static_cast<int>( line );
			*pColon = '\0';
		}
		Q_strncpy( szFile, szLoc, sizeof( szFile ) );

		if ( pIn )
		{
			const char *pFunc = pIn + 5;
			static const char prefix[] = "function '";
			if ( pEnd - pFunc >= sizeof( prefix ) && !strncmp( pFunc, prefix, sizeof( prefix ) - 1 ) &&
				pEnd[-1] == '\'' )
			{
				pFunc += sizeof( prefix ) - 1;
				const size_t nFunc = MIN( (size_t)( pEnd - pFunc - 1 ), sizeof( szFunc ) - 1 );
				memcpy( szFunc, pFunc, nFunc );
				szFunc[nFunc] = '\0';
			}
		}

		lua_newtable( L );
		lua_pushstring( L, szFile );      lua_setfield( L, -2, "File" );
		lua_pushinteger( L, iLineNo );    lua_setfield( L, -2, "Line" );
		lua_pushstring( L, szFunc );      lua_setfield( L, -2, "Function" );
		lua_rawseti( L, -2, ++iFrame );

		p = pEol ? pEol + 1 : NULL;
	}
}

// Declared here so the registrar below can publish it; defined next to the
// other Lua entry points further down.
static int HL2SB_LuaRunString( lua_State *L );
static int HL2SB_LuaCompileString( lua_State *L );

void HL2SB_LuaRegisterErrorCollector( lua_State *L )
{
	if ( L == NULL )
		return;

#ifdef CLIENT_DLL
	if ( L == LGameUI )
	{
		lua_pushlightuserdata( L, &s_MenuErrorRegistryKey );
		lua_pushboolean( L, 1 );
		lua_rawset( L, LUA_REGISTRYINDEX );
	}
#endif
	lua_pushcfunction( L, HL2SB_LuaGetErrors );
	lua_setglobal( L, "hl2sb_getluaerrors" );

	lua_pushcfunction( L, HL2SB_LuaClearErrors );
	lua_setglobal( L, "hl2sb_clearluaerrors" );

	lua_pushcfunction( L, HL2SB_LuaErrorCount );
	lua_setglobal( L, "hl2sb_luaerrorcount" );

	lua_pushcfunction( L, HL2SB_LuaSetClipboardText );
	lua_setglobal( L, "hl2sb_setclipboardtext" );

	lua_pushcfunction( L, HL2SB_LuaReportError );
	lua_setglobal( L, "hl2sb_reportluaerror" );

	// HL2SB: GMod's RunString / RunStringEx globals.  GMod registers the same C
	// function for both names (see the reference binding); addons and the
	// shipped gamemode use them to run a snippet with an explicit chunk name
	// ("lua_run#<entindex>" style), which is what makes their tracebacks read
	// back sensibly.  Registered for every realm (game client, game server and
	// the menu state), because each of them calls this registrar.
	lua_pushcfunction( L, HL2SB_LuaRunString );
	lua_setglobal( L, "RunString" );
	lua_pushcfunction( L, HL2SB_LuaRunString );
	lua_setglobal( L, "RunStringEx" );
	lua_pushcfunction( L, HL2SB_LuaCompileString );
	lua_setglobal( L, "CompileString" );
}

// HL2SB: dispatch errors and feed the collector. Shared by the C error
// path (luasrc_report_error: loaders, RunString, lua_pcall failures) and the
// Lua-side report path (hl2sb_reportluaerror, which hook.lua calls when a hook
// callback or gamemode method throws inside xpcall).  In the reference both of
// those reach hook.Run("OnLuaError"), so a hook-callback crash produces the
// same in-game notification a top-level script error does.
//
// g_bReportingLuaError makes this non-reentrant: a consumer of OnLuaError that
// itself errors would otherwise recurse forever.
void HL2SB_DispatchLuaErrorHooks( lua_State *L, const char *pszError, const char *pszTraceback )
{
	if ( g_bReportingLuaError )
		return;
	g_bReportingLuaError = true;
	if ( !pszError )
		pszError = "(no error message)";

	// We need a traceback for the stack table.  The caller may have one (the
	// Lua-side path passes what it captured); if not, build it here -- level 0,
	// because this runs from C, which is not a CallInfo frame, so level 1 would
	// drop the very frame that raised the error.
	char szTraceback[2048];
	char szMessage[HL2SB_LUAERR_MAX_MSG];
	const char *pStack = pszError ? strstr( pszError, "\nstack traceback:" ) : NULL;
	if ( pStack )
	{
		if ( !pszTraceback )
			pszTraceback = pszError;
		const size_t size = MIN( (size_t)( pStack - pszError ), sizeof( szMessage ) - 1 );
		memcpy( szMessage, pszError, size );
		szMessage[size] = '\0';
		pszError = szMessage;
	}
	szTraceback[0] = '\0';
	if ( pszTraceback != NULL )
	{
		Q_strncpy( szTraceback, pszTraceback, sizeof( szTraceback ) );
	}
	else
	{
		luaL_traceback(L, L, pszError, 0);
		if (lua_isstring(L, -1))
			Q_strncpy(szTraceback, lua_tostring(L, -1), sizeof(szTraceback));
		lua_pop(L, 1);
	}

	// Feed the process-wide collector BEFORE the hooks -- a hook may error
	// itself (the guard above only stops recursion of THIS function).
	HL2SB_RecordLuaError( L, pszError, szTraceback );

#ifdef CLIENT_DLL
	// The menu callback is delivered from the UI frame, after its scripts have
	// initialized and outside any active menu render or Lua call.
	if ( HL2SB_IsMenuErrorState( L ) )
	{
		g_bReportingLuaError = false;
		return;
	}
#endif

	char szErrAddon[128];
	HL2SB_ErrorAddonFromTraceback(szTraceback, szErrAddon, sizeof(szErrAddon));

	const char *pszRealm = HL2SB_ErrorRealmName( HL2SB_GetErrorRealm( L ) );

	// GMod's error hook:
	//     hook.Run( "OnLuaError", error, realm, stack, name, id )
	// `stack` is an array of { File, Line, Function } frames; `name` is the
	// addon folder when the traceback names one (this fork has no workshop
	// metadata, so `id` is always nil).
	LUA_CALL_HOOK_FOR_STATE_BEGIN(L, "OnLuaError");
		lua_pushstring(L, pszError);
		lua_pushstring(L, pszRealm);
		HL2SB_PushErrorStackLua(L, szTraceback);
		if (Q_stricmp(szErrAddon, "Other") == 0)
			lua_pushnil(L);
		else
			lua_pushstring(L, szErrAddon);
		lua_pushnil(L);   // id: no workshop id available in this fork
	LUA_CALL_HOOK_FOR_STATE_END(L, 5, 0);

	g_bReportingLuaError = false;
}

bool HL2SB_ReportLuaStrictIssue( lua_State *state, const char *format, ... )
{
	static ConVarRef strict( "lua_strict" );
	if ( !strict.IsValid() || !strict.GetBool() )
		return false;

	char message[256];
	va_list args;
	va_start( args, format );
	V_vsnprintf( message, sizeof( message ), format, args );
	va_end( args );
	luasrc_LuaConsoleMsg( state, message, 'W', true );
	HL2SB_DispatchLuaErrorHooks( state, message, NULL );
	return true;
}

#ifdef CLIENT_DLL
void HL2SB_FlushMenuLuaErrors()
{
	lua_State *menu = LGameUI;
	if ( !menu || g_bReportingLuaError )
		return;

	for ( int i = 0; i < 32; ++i )
	{
		HL2SBLocalLuaError error;
		if ( !HL2SB_DequeueLocalLuaError( &error ) )
			break;
		if ( error.realm == HL2SB_LUA_ERROR_SERVER &&
			!HL2SB_StoreLuaError( error.realm, error.message, error.traceback ) )
			continue;

		char addon[128];
		HL2SB_ErrorAddonFromTraceback( error.traceback, addon, sizeof( addon ) );
		g_bReportingLuaError = true;
		LUA_CALL_HOOK_FOR_STATE_BEGIN( menu, "OnLuaError" );
			lua_pushstring( menu, error.message );
			lua_pushstring( menu, HL2SB_ErrorRealmName( error.realm ) );
			HL2SB_PushErrorStackLua( menu, error.traceback );
			if ( !Q_strcmp( addon, "Other" ) )
				lua_pushnil( menu );
			else
				lua_pushstring( menu, addon );
			lua_pushnil( menu );
		LUA_CALL_HOOK_FOR_STATE_END( menu, 5, 0 );
		g_bReportingLuaError = false;
	}
}
#endif

LUA_API void luasrc_report_error (lua_State *L, const char *pszError) {
  if (!pszError)
    pszError = "(no error message)";

  // HL2SB: this is THE place a Lua error becomes visible, so it is where the red
  // comes from (GMod shows Lua errors in colour; a plain Warning is easy to lose in
  // a scrolling console).  luasrc_LuaErrorMsg() prints coloured AND still Warning()s,
  // so the text keeps landing in engine.log.
  luasrc_LuaErrorMsg(pszError);

  // HL2SB: the hook firing + collection is shared with the Lua-side report
  // path (see HL2SB_DispatchLuaErrorHooks).
  HL2SB_DispatchLuaErrorHooks( L, pszError, NULL );
}

// HL2SB: the GLua source rewrite, factored out of luasrc_dofile so RunString /
// RunStringEx (GMod's string runners) get exactly the same dialect handling:
// LuaJIT handles GLua operators and comments. The engine expands
// DEFINE_BASECLASS to `local BaseClass = baseclass.Get` in source code.
//
// pIn must already be CRLF-normalised.  On success *ppOut is a malloc'd buffer
// (caller frees) and *pnOut its length; on OOM it returns false with *ppOut NULL.
// Non-static: the Lua prepare workers (lua_prepare.cpp) apply the same rewrite.
bool HL2SB_RewriteGLuaSource( const char *pIn, int nLen, char **ppOut, size_t *pnOut )
{
	// 2x, not 1x: every rewrite below is length-preserving except
	// DEFINE_BASECLASS, whose replacement (30 bytes) is nearly twice the token
	// (16), so a 1x buffer would overflow on a file that uses it.
	char *pOut = (char *)malloc( (size_t)nLen * 2 + 1 );
	if ( !pOut )
	{
		*ppOut = NULL;
		*pnOut = 0;
		return false;
	}

	size_t o = 0;
	enum EState { CODE, SQ_STR, DQ_STR, LONG_STR, LINE_COMMENT, LONG_COMMENT, BLOCK_COMMENT } state = CODE;
	int longEquals = 0;
	int i2 = 0;
	while ( i2 < nLen )
	{
		char c = pIn[i2];
		switch ( state )
		{
		case SQ_STR:
			pOut[o++] = c;
			if ( c == '\\' && i2 + 1 < nLen ) { pOut[o++] = pIn[++i2]; }
			else if ( c == '\'' ) state = CODE;
			i2++;
			break;
		case DQ_STR:
			pOut[o++] = c;
			if ( c == '\\' && i2 + 1 < nLen ) { pOut[o++] = pIn[++i2]; }
			else if ( c == '"' ) state = CODE;
			i2++;
			break;
		case LONG_STR:
		case LONG_COMMENT:
		{
			// Lua long delimiters may contain any number of '=' characters.
			// Only the matching closing delimiter ends this string or comment.
			if ( c == ']' )
			{
				int end = i2 + 1;
				while ( end < nLen && pIn[end] == '=' ) ++end;
				if ( end < nLen && pIn[end] == ']' && end - i2 - 1 == longEquals )
				{
					while ( i2 <= end ) pOut[o++] = pIn[i2++];
					state = CODE;
					break;
				}
			}
			pOut[o++] = c;
			i2++;
			break;
		}
		case LINE_COMMENT:
			pOut[o++] = c;
			if ( c == '\n' || c == '\r' ) state = CODE;
			i2++;
			break;
		case BLOCK_COMMENT:
			pOut[o++] = pIn[i2++];
			if ( c == '*' && i2 < nLen && pIn[i2] == '/' )
			{
				pOut[o++] = pIn[i2++];
				state = CODE;
			}
			break;
		default: // CODE
			if ( c == '\'' ) { pOut[o++] = c; state = SQ_STR; i2++; }
			else if ( c == '"' ) { pOut[o++] = c; state = DQ_STR; i2++; }
			else if ( c == '[' )
			{
				int end = i2 + 1;
				while ( end < nLen && pIn[end] == '=' ) ++end;
				if ( end < nLen && pIn[end] == '[' )
				{
					longEquals = end - i2 - 1;
					while ( i2 <= end ) pOut[o++] = pIn[i2++];
					state = LONG_STR;
				}
				else pOut[o++] = pIn[i2++];
			}
			else if ( c == '-' && i2 + 1 < nLen && pIn[i2+1] == '-' )
			{
				pOut[o++] = c; pOut[o++] = pIn[++i2]; i2++;
				if ( i2 < nLen && pIn[i2] == '[' )
				{
					int end = i2 + 1;
					while ( end < nLen && pIn[end] == '=' ) ++end;
					if ( end < nLen && pIn[end] == '[' )
					{
						longEquals = end - i2 - 1;
						while ( i2 <= end ) pOut[o++] = pIn[i2++];
						state = LONG_COMMENT;
					}
					else state = LINE_COMMENT;
				}
				else state = LINE_COMMENT;
			}
			else if ( c == '/' && i2 + 1 < nLen && ( pIn[i2+1] == '/' || pIn[i2+1] == '*' ) )
			{
				pOut[o++] = pIn[i2++];
				state = pIn[i2] == '/' ? LINE_COMMENT : BLOCK_COMMENT;
				pOut[o++] = pIn[i2++];
			}
			else if ( ( ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || c == '_' ) &&
			          ( i2 == 0 || !( ( pIn[i2-1] >= 'a' && pIn[i2-1] <= 'z' ) ||
			                          ( pIn[i2-1] >= 'A' && pIn[i2-1] <= 'Z' ) ||
			                          ( pIn[i2-1] >= '0' && pIn[i2-1] <= '9' ) ||
			                          pIn[i2-1] == '_' ) ) &&
			          i2 + 16 <= nLen &&
			          !Q_strnicmp( pIn + i2, "DEFINE_BASECLASS", 16 ) &&
			          ( i2 + 16 >= nLen || !( ( pIn[i2+16] >= 'a' && pIn[i2+16] <= 'z' ) ||
			                                  ( pIn[i2+16] >= 'A' && pIn[i2+16] <= 'Z' ) ||
			                                  ( pIn[i2+16] >= '0' && pIn[i2+16] <= '9' ) ||
			                                  pIn[i2+16] == '_' ) ) )
			{
				static const char szDefineBaseClass[] = "local BaseClass = baseclass.Get";
				for ( const char *p = szDefineBaseClass; *p; ++p )
					pOut[o++] = *p;
				i2 += 16;
			}
			else { pOut[o++] = c; i2++; }
			break;
		}
	}

	*ppOut = pOut;
	*pnOut = o;
	return true;
}

// Compile a named GLua chunk without executing it. Keep the error object
// available to callers that request quiet compilation.
static int HL2SB_LuaCompileString( lua_State *L )
{
	size_t length = 0;
	const char *source = luaL_checklstring( L, 1, &length );
	const char *identifier = luaL_checkstring( L, 2 );
	const bool reportError = lua_isnoneornil( L, 3 ) || lua_toboolean( L, 3 );
	const char *chunkName = lua_pushfstring( L, "@%s", identifier );

	char *translated = NULL;
	size_t translatedLength = 0;
	// The shared rewriter uses int indices and looks ahead up to 16 bytes.
	if ( length > 2147483647u - 16u )
		lua_pushfstring( L, "%s: source is too long", identifier );
	else if ( !HL2SB_RewriteGLuaSource( source, (int)length, &translated, &translatedLength ) )
		lua_pushfstring( L, "%s: out of memory translating source", identifier );
	else
	{
		const int status = luaL_loadbufferx( L, translated, translatedLength, chunkName, "t" );
		free( translated );
		if ( status == 0 )
			return 1;
	}

	if ( reportError )
	{
		luasrc_report_error( L, lua_tostring( L, -1 ) );
		lua_pushnil( L );
	}
	return 1;
}

// HL2SB: the shared core behind GMod's RunString / RunStringEx globals AND the
// lua_run / lua_run_cl console commands -- in the reference both go through the
// one CLuaInterface::RunStringEx (with the same DEFINE_BASECLASS rewrite and
// lexer-level // / != compat, so the GLua dialect works identically in a file
// and in a console one-liner).
//
// bReportError true  = report through luasrc_report_error and return non-zero.
// bReportError false = leave an error message on the stack for the Lua caller.
static int HL2SB_RunStringCore( lua_State *L, const char *pszCode, const char *pszIdentifier, bool bReportError )
{
	if ( !pszCode || pszCode[0] == '\0' )
	{
		Msg( "Not running script %s - it's too short.\n", pszIdentifier );
		if ( !bReportError )
		{
			lua_pushstring( L, "Invalid script - or too short." );
			return 1;
		}
		return 1;
	}

	if ( pszCode[0] == '\x1b' )
	{
		// Bytecode is not accepted (the reference core prints this and bails).
		Msg( "RunString: Cannot run byte code!\n" );
		if ( !bReportError )
		{
			lua_pushstring( L, "Cannot run byte code!" );
			return 1;
		}
		return 1;
	}

	// Normalise CRLF, then run the same GLua rewrite the file loader uses.
	int nLen = (int)strlen( pszCode );
	char *pClean = (char *)malloc( nLen + 1 );
	if ( !pClean )
		return 0;
	int nClean = 0;
	for ( int i = 0; i < nLen; i++ )
	{
		if ( pszCode[i] != '\r' )
			pClean[nClean++] = pszCode[i];
	}
	pClean[nClean] = '\0';

	char *pOut = NULL;
	size_t nOut = 0;
	if ( !HL2SB_RewriteGLuaSource( pClean, nClean, &pOut, &nOut ) )
	{
		free( pClean );
		return 0;
	}
	free( pClean );

	char chunkname[ 256 ];
	Q_snprintf( chunkname, sizeof( chunkname ), "@%s", pszIdentifier );

	int iError = luaL_loadbuffer( L, pOut, nOut, chunkname );
	free( pOut );

	if ( iError == 0 )
		iError = bReportError ? HL2SB_CallLuaChunk( L, 0 ) : lua_pcall( L, 0, 0, 0 );

	if ( iError != 0 )
	{
		if ( !bReportError )
		{
			if ( !lua_tostring( L, -1 ) )
			{
				const char *pszType = luaL_typename( L, -1 );
				lua_pop( L, 1 );
				lua_pushfstring( L, "Lua error (%s)", pszType );
			}
			return 1;
		}
		luasrc_report_error( L, lua_tostring( L, -1 ) );
		lua_pop( L, 1 );
		return 1;
	}
	return 0;
}

// HL2SB: GMod's RunString / RunStringEx Lua globals.  Reference signature:
//     RunString( code, identifier = "RunString(Ex)", handleError = true )
// It runs a source string as a chunk named "@<identifier>".
// handleError=false returns an error string on failure.
static int HL2SB_LuaRunString( lua_State *L )
{
	const char *pszCode = luaL_checkstring( L, 1 );
	const char *pszIdentifier = luaL_optstring( L, 2, "RunString(Ex)" );
	bool bHandleError = lua_isnoneornil( L, 3 ) ? true : ( lua_toboolean( L, 3 ) != 0 );

	const int result = HL2SB_RunStringCore( L, pszCode, pszIdentifier, bHandleError );
	return bHandleError ? 0 : result;
}

LUA_API int luasrc_dostring (lua_State *L, const char *string) {
  int iError = luaL_loadstring(L, string);
  if (iError == 0)
    iError = HL2SB_CallLuaChunk(L, LUA_MULTRET);
  if (iError != 0) {
    luasrc_report_error(L, lua_tostring(L, -1));
    lua_pop(L, 1);
  }
  return iError;
}

// GMod auto refresh (wiki: Auto_Refresh).  Every file this state executed is
// remembered together with its on-disk timestamp; a periodic tick re-executes
// the ones whose timestamp changed, which is the reference's "scripts are
// reloaded live when they are changed on disk".  -disableluarefresh turns it off
// and the lua_refresh_file command re-runs one file on demand.
struct LuaRefreshEntry_t
{
	char szFile[ MAX_PATH ];
	time_t tTime;
};

static LuaRefreshEntry_t s_LuaRefresh[ 512 ];
static int s_nLuaRefreshCount = 0;
static double s_flLuaRefreshNextCheck = 0.0;

static void LuaAutoRefreshTrack( const char *pszFile )
{
	if ( pszFile == NULL || pszFile[0] == '\0' || !g_pFullFileSystem )
		return;

	for ( int i = 0; i < s_nLuaRefreshCount; ++i )
	{
		if ( !Q_stricmp( s_LuaRefresh[i].szFile, pszFile ) )
		{
			s_LuaRefresh[i].tTime = g_pFullFileSystem->GetFileTime( pszFile, "MOD" );
			return;
		}
	}
	if ( s_nLuaRefreshCount >= (int)V_ARRAYSIZE( s_LuaRefresh ) )
		return;

	Q_strncpy( s_LuaRefresh[ s_nLuaRefreshCount ].szFile, pszFile, MAX_PATH );
	s_LuaRefresh[ s_nLuaRefreshCount ].tTime = g_pFullFileSystem->GetFileTime( pszFile, "MOD" );
	++s_nLuaRefreshCount;
}

void luasrc_AutoRefreshTick( void )
{
	if ( CommandLine() != NULL && CommandLine()->FindParm( "-disableluarefresh" ) )
		return;
	if ( L == NULL || !g_pFullFileSystem )
		return;

	double flNow = Plat_FloatTime();
	if ( flNow < s_flLuaRefreshNextCheck )
		return;
	s_flLuaRefreshNextCheck = flNow + 2.0;

	for ( int i = 0; i < s_nLuaRefreshCount; ++i )
	{
		time_t tNow = g_pFullFileSystem->GetFileTime( s_LuaRefresh[i].szFile, "MOD" );
		if ( tNow == 0 || tNow == s_LuaRefresh[i].tTime )
			continue;

		s_LuaRefresh[i].tTime = tNow;
		Msg( "[lua] refreshing %s\n", s_LuaRefresh[i].szFile );
		luasrc_dofile( L, s_LuaRefresh[i].szFile );
	}
}

#ifdef CLIENT_DLL
static bool HL2SB_ClientLuaRequiresServerApproval( lua_State *state )
{
	// Coroutines share their realm's registry. Keep menu Lua separate from
	// the per-map client state even if the menu calls through a coroutine.
	if ( !::L || lua_topointer( state, LUA_REGISTRYINDEX ) != lua_topointer( ::L, LUA_REGISTRYINDEX ) ||
		 !engine || engine->IsPlayingDemo() || sv_allowcslua.GetBool() )
		return false;

	const INetChannelInfo *channel = engine->GetNetChannelInfo();
	// Independent local dedicated servers use IP sockets just like remote
	// servers. Only the in-process single-player/listen host is exempt.
	if ( !channel || channel->IsLoopback() )
		return false;

	ConVarRef cheats( "sv_cheats" );
	return !cheats.IsValid() || !cheats.GetBool();
}

static bool HL2SB_LuaSourceNeedsManifest( const char *source )
{
	char path[MAX_PATH];
	Q_strncpy( path, source, sizeof( path ) );
	Q_FixSlashes( path, '/' );
	return !Q_strnicmp( path, "addons/", 7 ) || Q_stristr( path, "/addons/" ) ||
		Q_stristr( path, ".gma/" ) || !Q_strnicmp( path, "cache/hl2sb_lua/", 16 ) ||
		Q_stristr( path, "/cache/hl2sb_lua/" );
}

static bool HL2SB_LuaMatchesServerManifest( const char *filename, char *contents, int size ){
	if ( !networkstringtable || size <= 0 )
		return false;

	char path[MAX_PATH];
	Q_strncpy( path, filename, sizeof( path ) );
	Q_FixSlashes( path, '/' );
	const char *name = path;
	if ( !Q_strnicmp( path, "lua/", 4 ) )
		name += 4;
	else if ( const char *luaRoot = Q_stristr( path, "/lua/" ) )
		name = luaRoot + 5;

	INetworkStringTable *table = networkstringtable->FindTable( "client_lua_files" );
	if ( !table )
		return false;
	const int index = table->FindStringIndex( name );
	if ( index <= 0 || index >= table->GetNumStrings() || Q_strcmp( name, table->GetString( index ) ) )
		return false;

	int expectedLength = 0;
	const void *expected = table->GetStringUserData( index, &expectedLength );
	unsigned char digest[32];
	if ( !expected || expectedLength != sizeof( digest ) )
		return false;
	// AddCSLuaFile and the engine transfer hash the original bytes plus NUL.
	contents[size] = '\0';
	LuaFileHash( contents, size + 1, digest );
	return memcmp( digest, expected, sizeof( digest ) ) == 0;
}
#endif

// HL2SB: where does Lua script loading spend its time?  The loaders are a
// single thread, so the split between filesystem reads, GLua source rewriting,
// compilation and execution decides what can actually be parallelised.
static uint64 s_nLuaLoadFiles = 0, s_nLuaLoadBytes = 0, s_nLuaLoadPrepared = 0;
static double s_flLuaLoadRead = 0, s_flLuaLoadRewrite = 0, s_flLuaLoadCompile = 0, s_flLuaLoadExec = 0;
static void HL2SB_ReportLuaLoadStats( void )
{
#ifdef CLIENT_DLL
	const char *realm = "client";
#else
	const char *realm = "server";
#endif
	Msg( "[Lua] load stats (%s): files=%llu prepared=%llu %.1f MiB | read=%.0fms rewrite=%.0fms compile=%.0fms exec=%.0fms\n",
		 realm, (unsigned long long)s_nLuaLoadFiles, (unsigned long long)s_nLuaLoadPrepared,
		 s_nLuaLoadBytes / (1024.0 * 1024.0), s_flLuaLoadRead * 1000.0, s_flLuaLoadRewrite * 1000.0,
		 s_flLuaLoadCompile * 1000.0, s_flLuaLoadExec * 1000.0 );
}
static void HL2SB_CountLuaLoadFile( void )
{
	++s_nLuaLoadFiles;
	if ( ( s_nLuaLoadFiles % 256 ) == 0 )
		HL2SB_ReportLuaLoadStats();
}

static int HL2SB_LoadLuaFile (lua_State *L, const char *filename, LuaFileLoadMode mode) {

	// HL2SB: an ABSOLUTE path cannot be opened with pathID "MOD" (see
	// LuaMakeRelative) -- several loaders hand us RelativePathToFullPath output,
	// and every one of those reported
	//     [Lua] FAILED d:/...vgui.lua: cannot open ...: No such file or directory
	// for a file that exists.  Convert first; the check below then sees it.
	// LuaMakeRelative (not the raw FullPathToRelativePath!) also maps absolute
	// paths INTO a mounted .gma back to their archive-relative form, which the
	// pack-backed search path then opens directly.
	char szRelative[MAX_PATH];
	Q_strncpy( szRelative, ( filename != NULL ) ? filename : "", sizeof( szRelative ) );
	LuaMakeRelative( szRelative, sizeof( szRelative ) );
	filename = szRelative;

	char fullPath[MAX_PATH] = { 0 };
	if ( filesystem )
		filesystem->RelativePathToFullPath( filename, "MOD", fullPath, sizeof( fullPath ) );
	if ( luasrc_PathInDisabledAddon( filename ) || luasrc_PathInDisabledAddon( fullPath ) )
	{
		if ( hl2sb_dev_msgs.GetBool() )
		luasrc_LuaInfoMsgF( "[Lua] %s: addon is DISABLED - skipped\n", filename );
		if ( mode == LUA_FILE_REQUIRE )
			return HL2SB_LUA_FILE_SKIPPED;
		if ( mode == LUA_FILE_COMPILE )
			luaL_loadstring( L, "" );
		return 0;
	}

#ifdef CLIENT_DLL
	const bool restricted = HL2SB_ClientLuaRequiresServerApproval( L );
	const bool needsManifest = restricted &&
		( HL2SB_LuaSourceNeedsManifest( fullPath ) || HL2SB_LuaSourceNeedsManifest( filename ) );
#endif

	// Worker-prepared source: the filesystem read and the GLua rewrite already
	// happened on another thread, so only compilation and execution remain
	// here.  Files a remote server's manifest has to hash keep the raw path.
	LuaPreparedSource_t prepared = { NULL, 0 };
	bool bPrepared = false;
#ifdef CLIENT_DLL
	if ( !( restricted && needsManifest ) )
#endif
	{
		LuaPrepare_PrefetchDirectory( filename );
		bPrepared = LuaPrepare_Take( filename, prepared );
	}
	char *pOut = NULL;
	size_t o = 0;
	if ( bPrepared )
	{
		pOut = prepared.m_pText;
		o = (size_t)prepared.m_nLength;
	}

	// GLua syntax compat: stock GMod scripts (and many workshop SWEPs) use
	// C-style `//` line comments and the `!=` operator, which standard Lua 5.1
	// rejects. Rewrite them in memory before loading: `//` -> `--`,
	// `!=` -> `~=`. String literals and comments are tracked so their
	// contents are left untouched. Falls back to plain luaL_dofile when the
	// file is not visible through the engine filesystem.
	if ( !bPrepared && ( !filesystem || !filesystem->FileExists( filename, "MOD" ) ) )
	{
		if ( mode == LUA_FILE_REQUIRE )
			return HL2SB_LUA_FILE_SKIPPED;
#ifdef CLIENT_DLL
		// Don't fall back to the process filesystem while a remote server
		// restricts client Lua. Normal game files come from the MOD mounts.
		if ( restricted )
			return HL2SB_LUA_FILE_SKIPPED;
#endif
		LuaAutoRefreshTrack( filename );
		const double flFallbackStart = Plat_FloatTime();
		int iFallback = luaL_loadfile(L, filename);
		if ( iFallback == 0 && mode == LUA_FILE_EXECUTE )
			iFallback = lua_pcall( L, 0, LUA_MULTRET, 0 );
		s_flLuaLoadCompile += Plat_FloatTime() - flFallbackStart;
		HL2SB_CountLuaLoadFile();
		if (iFallback != 0) {
			// HL2SB: greppable marker.  Bulk-importing GMod's derma/ or vgui/
			// (100+ files) has to be triageable from the log alone, so every
			// load failure names its own file.
			luasrc_LuaErrorMsgF( "[Lua] FAILED %s: %s", filename, lua_tostring(L, -1) );
			HL2SB_DispatchLuaErrorHooks( L, lua_tostring( L, -1 ), NULL );
			lua_pop(L, 1);
		}
		return iFallback;
	}

	// Read + rewrite on the main thread only when a prepared buffer was not
	// available.  `pOut`/`o` are hoisted above so both paths converge below.
	if ( !bPrepared )
	{
	FileHandle_t fh;
	{
		const double flOpenStart = Plat_FloatTime();
		fh = g_pFullFileSystem->Open( filename, "rb", "MOD" );
		s_flLuaLoadRead += Plat_FloatTime() - flOpenStart;
	}
	const double flReadStart = Plat_FloatTime();
	if ( !fh )
	{
		luasrc_LuaWarnMsgF( "luasrc_dofile: cannot open %s\n", filename );
		lua_pushnil( L );
		lua_pushfstring( L, "cannot open %s: No such file or directory", filename );
		return 2;
	}
	int nSize = g_pFullFileSystem->Size( fh );
	char *pBuf = (char *)malloc( nSize + 1 );
	int nRead = 0;
	if ( pBuf )
		nRead = g_pFullFileSystem->ReadEx( pBuf, nSize, nSize, fh );
	g_pFullFileSystem->Close( fh );
	s_flLuaLoadRead += Plat_FloatTime() - flReadStart;
	if ( pBuf )
	{
		s_nLuaLoadBytes += (uint64)nRead;
		HL2SB_CountLuaLoadFile();
	}
	if ( !pBuf )
	{
		Warning( "luasrc_dofile: out of memory reading %s\n", filename );
		lua_pushnil( L );
		lua_pushfstring( L, "out of memory reading %s", filename );
		return 2;
	}

#ifdef CLIENT_DLL
	if ( needsManifest && ( nRead != nSize || !HL2SB_LuaMatchesServerManifest( filename, pBuf, nRead ) ) )
	{
		free( pBuf );
		if ( hl2sb_dev_msgs.GetBool() )
			luasrc_LuaInfoMsgF( "[Lua] %s: not approved by the remote server - skipped\n", filename );
		return HL2SB_LUA_FILE_SKIPPED;
	}
#endif
	LuaAutoRefreshTrack( filename );

	const double flRewriteStart = Plat_FloatTime();
	// Normalise CRLF (Source files may be checked out either way).
	int nClean = 0;
	for ( int i = 0; i < nRead; i++ )
	{
		if ( pBuf[i] != '\r' )
			pBuf[nClean++] = pBuf[i];
	}

	// HL2SB: 2x buffer, GLua dialect rewrite (see HL2SB_RewriteGLuaSource).
	if ( !HL2SB_RewriteGLuaSource( pBuf, nClean, &pOut, &o ) )
	{
		free( pBuf );
		Warning( "luasrc_dofile: out of memory translating %s\n", filename );
		lua_pushnil( L );
		lua_pushfstring( L, "out of memory translating %s", filename );
		return 2;
	}
	free( pBuf );
	s_flLuaLoadRewrite += Plat_FloatTime() - flRewriteStart;
	}
	else
	{
		LuaAutoRefreshTrack( filename );
	}
	if ( bPrepared )
	{
		++s_nLuaLoadPrepared;
		s_nLuaLoadBytes += (uint64)o;
		HL2SB_CountLuaLoadFile();
	}

	char chunkname[ MAX_PATH + 16 ];
	Q_snprintf( chunkname, sizeof( chunkname ), "@%s", filename );

	const double flCompileStart = Plat_FloatTime();
	int iError = luaL_loadbuffer( L, pOut, o, chunkname );
	s_flLuaLoadCompile += Plat_FloatTime() - flCompileStart;
	if ( iError == 0 && mode == LUA_FILE_EXECUTE )
	{
		const double flExecStart = Plat_FloatTime();
		iError = lua_pcall( L, 0, LUA_MULTRET, 0 );
		s_flLuaLoadExec += Plat_FloatTime() - flExecStart;
	}
	if ( iError != 0 ) {
		luasrc_LuaErrorMsgF( "[Lua] FAILED %s: %s", filename, lua_tostring(L, -1) );
		HL2SB_DispatchLuaErrorHooks( L, lua_tostring( L, -1 ), NULL );
		lua_pop(L, 1);
	}
	free( pOut );
	return iError;
}

LUA_API int luasrc_dofile (lua_State *L, const char *filename) {
	return HL2SB_LoadLuaFile( L, filename, LUA_FILE_EXECUTE );
}

#ifndef CLIENT_DLL
extern void HL2SB_InstallNativeUserMessages( lua_State *L );
#endif

static int HL2SB_SetDefaultNextbotBase( lua_State *state )
{
    luaL_checktype( state, 1, LUA_TTABLE );
    lua_getfield( state, 1, "Type" );
    const char *type = lua_tostring( state, -1 );
    const bool nextbot = type && !Q_strcmp( type, "nextbot" );
    lua_pop( state, 1 );
    if ( !nextbot )
        return 0;

    lua_getfield( state, 1, "Base" );
    const bool hasBase = !lua_isnil( state, -1 );
    lua_pop( state, 1 );
    if ( !hasBase )
    {
        lua_pushliteral( state, "base_nextbot" );
        lua_setfield( state, 1, "Base" );
    }
    return 0;
}

static void HL2SB_FinishGameplayLuaModules( lua_State *state )
{
    const int top = lua_gettop( state );
    lua_getfield( state, LUA_REGISTRYINDEX, "HL2SB.GameplayLuaModulesReady" );
    const bool ready = lua_toboolean( state, -1 ) != 0;
    lua_pop( state, 1 );
    if ( ready )
        return;

    lua_pushboolean( state, true );
    lua_setfield( state, LUA_REGISTRYINDEX, "HL2SB.GameplayLuaModulesReady" );
#ifndef _WIN32
    HL2SB_InstallBinaryModuleQuery( state );
#endif

    lua_getglobal( state, "hook" );
    if ( lua_istable( state, -1 ) )
    {
        lua_getfield( state, -1, "Add" );
        if ( lua_isfunction( state, -1 ) )
        {
            lua_pushliteral( state, "PreRegisterSENT" );
            lua_pushliteral( state, "HL2SBNextbotDefaultBase" );
            lua_pushcfunction( state, HL2SB_SetDefaultNextbotBase );
            luasrc_pcall( state, 3, 0, 0 );
        }
    }
    lua_settop( state, top );

#ifndef CLIENT_DLL
    // Non-sandbox modes use the same cleanup categories before gamemode init.
    static const char *const categories[] = {
        "props", "ragdolls", "effects", "npcs", "constraints", "ropeconstraints", "sents", "vehicles"
    };
    lua_getglobal( state, "cleanup" );
    if ( lua_istable( state, -1 ) )
    {
        lua_getfield( state, -1, "Register" );
        if ( lua_isfunction( state, -1 ) )
        {
            for ( int i = 0; i < ARRAYSIZE( categories ); ++i )
            {
                lua_pushvalue( state, -1 );
                lua_pushstring( state, categories[i] );
                if ( luasrc_pcall( state, 1, 0, 0 ) != 0 )
                    break;
            }
        }
    }
    lua_settop( state, top );
#else
    // Register the bundled aliases before the Lua bootstrap creates Derma fonts.
    static const struct
    {
        const char *family;
        const char *file;
    } fonts[] = {
        { "Roboto", "resource/Roboto-Regular.ttf" },
        { "Roboto", "resource/Roboto-Bold.ttf" },
        { "Roboto", "resource/Roboto-Italic.ttf" },
        { "Roboto", "resource/Roboto-BoldItalic.ttf" },
        { "Roboto", "resource/Roboto-Medium.ttf" },
        { "Roboto", "resource/Roboto-MediumItalic.ttf" },
        { "Roboto", "resource/Roboto-Light.ttf" },
        { "Roboto", "resource/Roboto-LightItalic.ttf" },
        { "Roboto", "resource/Roboto-Thin.ttf" },
        { "Roboto", "resource/Roboto-ThinItalic.ttf" },
        { "Roboto", "resource/Roboto-Black.ttf" },
        { "Roboto", "resource/Roboto-BlackItalic.ttf" },
        { "Roboto", "resource/Roboto-Condensed.ttf" },
        { "Roboto", "resource/Roboto-BoldCondensed.ttf" },
        { "Roboto", "resource/Roboto-BoldCondensedItalic.ttf" },
        { "Roboto", "resource/Roboto-CondensedItalic.ttf" },
        { "HalfLife2", "resource/halflife2.ttf" },
        { "HL2MP", "resource/hl2mp.ttf" },
        { "HL2SB", "resource/hl2sb.ttf" },
        { "HL2EP2", "resource/hl2ep2.ttf" },
        { "HL2cross", "resource/HL2crosshairs.ttf" },
        { "cs", "resource/cs.ttf" },
        { "cs", "resource/csd.ttf" },
        { "Counter-Strike", "resource/cstrike.ttf" },
        { "Akbar", "resource/akbar.ttf" },
        { "Coolvetica", "resource/coolvetica.ttf" }
    };
    if ( vgui::surface() )
    {
        for ( int i = 0; i < ARRAYSIZE( fonts ); ++i )
        {
            if ( !vgui::surface()->AddCustomFontFile( fonts[i].family, fonts[i].file ) )
                Msg( "[HL2SB] AddCustomFontFile failed for '%s' (%s) -- that family will fall back\n",
                    fonts[i].family, fonts[i].file );
        }
    }
#endif
}

// Original modules execute once per Lua state and follow their owning realm.
static bool HL2SB_ShouldLoadModule( lua_State *state, const char *name )
{
    // This module registers Derma controls and is required after Derma initialization.
    if ( !Q_stricmp( name, "notification.lua" ) )
        return false;
    static const char *const clientOnly[] = {
        "draw.lua", "markup.lua", "effects.lua", "halo.lua", "killicon.lua",
        "spawnmenu.lua", "controlpanel.lua", "presets.lua", "menubar.lua",
        "matproxy.lua", "notification.lua", "search.lua", NULL
    };
    lua_getglobal( state, "CLIENT" );
    const bool client = lua_toboolean( state, -1 ) != 0;
    lua_pop( state, 1 );
    if ( !client )
        for ( int i = 0; clientOnly[i]; ++i )
            if ( !Q_stricmp( name, clientOnly[i] ) )
                return false;
    return true;
}

static int HL2SB_LoadBootstrapModule( lua_State *state, const char *filename, const char *name )
{
    const int top = lua_gettop( state );
    char moduleName[128];
    Q_FileBase( name, moduleName, sizeof( moduleName ) );
    luaL_getsubtable( state, LUA_REGISTRYINDEX, LUA_LOADED_TABLE );
    lua_getfield( state, -1, moduleName );
    bool loaded = false;
    if ( lua_istable( state, -1 ) )
    {
        // Native libraries also publish tables before their Lua extension runs.
        lua_getfield( state, -1, "_NAME" );
        const char *publishedName = lua_tostring( state, -1 );
        loaded = publishedName && !Q_strcmp( publishedName, moduleName );
    }
    luaL_getsubtable( state, LUA_REGISTRYINDEX, "HL2SB.BootstrapModules" );
    lua_getfield( state, -1, moduleName );
    loaded = loaded || lua_toboolean( state, -1 ) != 0;
    lua_settop( state, top );
    if ( loaded )
        return 0;

    const int status = luasrc_dofile( state, filename );
    if ( status == 0 )
    {
        luaL_getsubtable( state, LUA_REGISTRYINDEX, "HL2SB.BootstrapModules" );
        lua_pushboolean( state, true );
        lua_setfield( state, -2, moduleName );
        lua_pop( state, 1 );
        // module() publishes its table. Plain global libraries need a cache entry too.
        luaL_getsubtable( state, LUA_REGISTRYINDEX, LUA_LOADED_TABLE );
        lua_getfield( state, -1, moduleName );
        if ( lua_isnil( state, -1 ) )
        {
            lua_pop( state, 1 );
            lua_getglobal( state, moduleName );
            if ( lua_isnil( state, -1 ) )
            {
                lua_pop( state, 1 );
                lua_pushboolean( state, true );
            }
            lua_setfield( state, -2, moduleName );
        }
    }
    else
    {
        // module() may publish its table before a chunk raises an error.
        luaL_getsubtable( state, LUA_REGISTRYINDEX, LUA_LOADED_TABLE );
        lua_pushnil( state );
        lua_setfield( state, -2, moduleName );
    }
    lua_settop( state, top );
    return status;
}

LUA_API void luasrc_dofolder (lua_State *L, const char *path)
{
	FileFindHandle_t fh;

	char searchPath[ 512 ];
	Q_snprintf( searchPath, sizeof( searchPath ), "%s/*.lua", path );

	char const *fn = g_pFullFileSystem->FindFirstEx( searchPath, "MOD", &fh );
	int nLoaded = 0;
	// HL2SB: count failures, and restore the stack after every file.  A chunk
	// that returns something at top level (LUA_MULTRET) would otherwise leave
	// its results behind, one more slot per file -- the same class of silent
	// stack leak that took the HUD down (see AGENTS.md 5.4.2).
	int nFailed = 0;
	const int nTop = lua_gettop( L );
	const bool moduleFolder = Q_stristr( path, "/includes/modules" ) != NULL;
#ifdef CLIENT_DLL
	const bool gameUIMenuFolder = L == LGameUI && !Q_stricmp( path, LUA_PATH_GAMEUI );
#endif
    if ( moduleFolder && HL2SB_LoadBootstrapModule( L, LUA_ROOT "/includes/util.lua", "util.lua" ) != 0 )
        ++nFailed;

	//-----------------------------------------------------------------------------
	// HL2SB: GMod's module dependency order.
	//
	// This folder used to load purely in directory order, but the GMod modules
	// imported into lua/includes/modules/ were written against GMod's own ordered
	// require list in its lua/includes/init.lua.  Four of them therefore failed to
	// load because the module they use had not been read yet:
	//
	//     cleanup.lua      needs hook         (cleanup < hook)
	//     construct.lua    needs duplicator   (construct < duplicator)
	//     numpad.lua       needs saverestore  (numpad < saverestore)
	//     entity_iter.lua  needs player       (entity_iter < player)
	//
	// Re-loading one is NOT an option: these files are plain dofile'd chunks with
	// no re-entry guard, so a second execution re-runs their `local tHooks = {}`
	// and silently detaches what the first pass registered (AGENTS.md 5.4).  Hence
	// two passes with a skip list rather than a reorder of one pass.
	//
	// Names that are not in this folder (hook.lua when this runs for
	// extensions/, for instance) are simply skipped, so this is safe for every
	// other dofolder call site.
	//-----------------------------------------------------------------------------
	static const char *s_pHL2SBFirst[] = {
		"utf8.lua", "baseclass.lua", "hook.lua", "net.lua", "timer.lua", "concommand.lua",
		"player_manager.lua", "player.lua", "entity_iter.lua",
		"saverestore.lua", "scripted_ents.lua", "weapons.lua",
		"duplicator.lua", "numpad.lua", "construct.lua", "constraint.lua",
		"cleanup.lua", "usermessage.lua", "properties.lua",
		"presets.lua",
		NULL
	};

	char szLoadedFirst[ ARRAYSIZE( s_pHL2SBFirst ) ][ 64 ];
	int nLoadedFirst = 0;

	for ( int k = 0; s_pHL2SBFirst[ k ] != NULL; ++k )
	{
		char relative[ 512 ];
		Q_snprintf( relative, sizeof( relative ), "%s/%s", path, s_pHL2SBFirst[ k ] );

		if ( !LuaFileExists( relative ) ||
		     ( moduleFolder && !HL2SB_ShouldLoadModule( L, s_pHL2SBFirst[k] ) ) )
			continue;

		char loadname[ 512 ];
		filesystem->RelativePathToFullPath( relative, "MOD", loadname, sizeof( loadname ) );

		if ( hl2sb_dev_msgs.GetBool() )
		luasrc_LuaInfoMsgF( "[Lua]   %s  (prerequisite)\n", relative );
		if ( ( moduleFolder ? HL2SB_LoadBootstrapModule( L, loadname, s_pHL2SBFirst[k] )
		                    : luasrc_dofile( L, loadname ) ) > 0 )
			++nFailed;
		lua_settop( L, nTop );

		Q_strncpy( szLoadedFirst[ nLoadedFirst ], s_pHL2SBFirst[ k ], sizeof( szLoadedFirst[ 0 ] ) );
		++nLoadedFirst;
	}

	while ( fn )
	{
#ifdef CLIENT_DLL
		// Older content installs may still have these retired menu entry points.
		if ( gameUIMenuFolder && ( !Q_stricmp( fn, "zz_gmod_original_menu.lua" ) ||
			!Q_stricmp( fn, "hl2sb_menu_entry.lua" ) ) )
		{
			fn = g_pFullFileSystem->FindNext( fh );
			continue;
		}
#endif
		if ( fn[0] != '.' )
		{
			// HL2SB: already loaded in the prerequisite pass above.
			bool bAlreadyLoaded = false;
			for ( int s = 0; s < nLoadedFirst; ++s )
			{
				if ( !Q_stricmp( fn, szLoadedFirst[ s ] ) )
				{
					bAlreadyLoaded = true;
					break;
				}
			}

			if ( bAlreadyLoaded || ( moduleFolder && !HL2SB_ShouldLoadModule( L, fn ) ) )
			{
				fn = g_pFullFileSystem->FindNext( fh );
				continue;
			}
			char ext[ 10 ];
			Q_ExtractFileExtension( fn, ext, sizeof( ext ) );

			if ( !Q_stricmp( ext, "lua" ) )
			{
				char relative[ 512 ];
				char loadname[ 512 ];
				Q_snprintf( relative, sizeof( relative ), "%s/%s", path, fn );
				filesystem->RelativePathToFullPath( relative, "MOD", loadname, sizeof( loadname ) );
				// HL2SB: load diagnostics - "which Lua files actually ran".
				if ( hl2sb_dev_msgs.GetBool() )
				luasrc_LuaInfoMsgF( "[Lua]   %s\n", relative );
				const int result = moduleFolder ? HL2SB_LoadBootstrapModule( L, loadname, fn ) : luasrc_dofile( L, loadname );
				if ( result > 0 )
					++nFailed;
				lua_settop( L, nTop );
				if ( result != HL2SB_LUA_FILE_SKIPPED )
					++nLoaded;
			}
		}

		fn = g_pFullFileSystem->FindNext( fh );
	}
	g_pFullFileSystem->FindClose( fh );
	if ( !Q_stricmp( path, LUA_PATH_MODULES ) )
		HL2SB_FinishGameplayLuaModules( L );
#ifndef CLIENT_DLL
	// Native recipient handling replaces the legacy sender after module loading.
	// The original usermessage receiver and addon scripts remain unchanged.
	if ( !Q_stricmp( path, LUA_PATH_MODULES ) )
		HL2SB_InstallNativeUserMessages( L );
#endif
	if ( nFailed > 0 )
		if ( hl2sb_dev_msgs.GetBool() )
		luasrc_LuaWarnMsgF( "[Lua] %s -> %d file(s), %d FAILED\n", path, nLoaded, nFailed );
	else
		if ( hl2sb_dev_msgs.GetBool() )
		Msg( "[Lua] %s -> %d file(s)\n", path, nLoaded );
}

//-----------------------------------------------------------------------------
// Purpose: HL2SB: collect the "*.lua" files under a folder, optionally walking
//          subfolders.  See luasrc_dofolder_sorted() for why this exists.
//-----------------------------------------------------------------------------
static void CollectLuaFiles ( const char *path, CUtlVector< CUtlString > &out, bool bRecurse )
{
	FileFindHandle_t fh;

	char searchPath[ 512 ];
	Q_snprintf( searchPath, sizeof( searchPath ), "%s/*", path );

	char const *fn = g_pFullFileSystem->FindFirstEx( searchPath, "MOD", &fh );
	while ( fn )
	{
		if ( fn[0] != '.' )
		{
			char relative[ 512 ];
			Q_snprintf( relative, sizeof( relative ), "%s/%s", path, fn );

			if ( g_pFullFileSystem->FindIsDirectory( fh ) )
			{
				if ( bRecurse )
				{
					CollectLuaFiles( relative, out, bRecurse );
				}
			}
			else
			{
				char ext[ 10 ];
				Q_ExtractFileExtension( fn, ext, sizeof( ext ) );
				if ( !Q_stricmp( ext, "lua" ) )
				{
					out.AddToTail( CUtlString( relative ) );
				}
			}
		}

		fn = g_pFullFileSystem->FindNext( fh );
	}
	g_pFullFileSystem->FindClose( fh );
}

static int __cdecl CompareLuaFileNames ( const CUtlString *pA, const CUtlString *pB )
{
	return Q_stricmp( pA->Get(), pB->Get() );
}

//-----------------------------------------------------------------------------
// Purpose: HL2SB: Garry's Mod's autorun scan.
//
//          GMod loads lua/autorun/*.lua and then lua/autorun/<realm>/** (it walks
//          into subfolders -- that is how lua/autorun/server/sensorbones/*.lua
//          ships), and it executes them in ALPHABETICAL order on every platform
//          ("Autorun lua files are sorted alphabetically (A-Z) on all OSes",
//          wiki: Lua_Loading_Order) because addons rely on that order.
//
//          luasrc_dofolder() above can do neither: it only matches "*.lua" in the
//          one folder and it executes in whatever order the file system hands the
//          entries over -- which also differs between Windows and Linux.  Autorun
//          therefore gets this loader instead.
//-----------------------------------------------------------------------------
//-----------------------------------------------------------------------------
// Purpose: load ONE named file out of lua/includes/.
//
//          This exists because GMod's engine calls its bootstrap files by name
//          -- lua/includes/init.lua -- instead of scanning the directory, and
//          the difference is not cosmetic.  A non-recursive scan of
//          lua/includes/ loads init.lua, then util.lua, then vgui_base.lua a
//          SECOND time, and that second pass re-runs all 54 lua/vgui controls:
//          derma.DefineControl() sees Controls[name] ~= nil, takes its reloading
//          branch, and every control dies in ReloadClass() ->
//          FindPanelsByClass() -> vgui.GetAll().  Result: 54 FAILED lines and
//          zero controls registered.  init.lua includes util.lua and
//          vgui_base.lua itself, so one named file is one pass.
//
//          Prints the same "[Lua]   <path>" line the folder loader does, so the
//          load order stays readable in ds_debug.log.
//-----------------------------------------------------------------------------
LUA_API int luasrc_dofile_includes (lua_State *L, const char *pszName)
{
	char relative[ MAX_PATH ];
	Q_snprintf( relative, sizeof( relative ), "%s/%s", LUA_PATH_INCLUDES, pszName );

	if ( !LuaFileExists( relative ) )
	{
		luasrc_LuaWarnMsgF( "[Lua] %s: not found -- GMod bootstrap NOT loaded\n", relative );
		return 1;
	}

	char fullpath[ MAX_PATH ];
	filesystem->RelativePathToFullPath( relative, "MOD", fullpath, sizeof( fullpath ) );

	if ( hl2sb_dev_msgs.GetBool() )
	Msg( "[Lua]   %s\n", relative );
	return luasrc_dofile( L, fullpath );
}

LUA_API void luasrc_dofolder_sorted (lua_State *L, const char *path, bool bRecurse)
{
	CUtlVector< CUtlString > files;
	CollectLuaFiles( path, files, bRecurse );

	if ( files.Count() > 0 )
	{
		files.Sort( CompareLuaFileNames );
	}

	int nFailed = 0;
	const int nTop = lua_gettop( L );
	for ( int i = 0; i < files.Count(); ++i )
	{
		char loadname[ 512 ];
		filesystem->RelativePathToFullPath( files[i].Get(), "MOD", loadname, sizeof( loadname ) );

		// HL2SB: a disabled addon must not autorun even if something still
		// mounts it (see luasrc_PathInDisabledAddon)
		if ( luasrc_PathInDisabledAddon( loadname ) )
		{
			if ( hl2sb_dev_msgs.GetBool() )
			Msg( "[Lua]   %s: addon is DISABLED - skipped\n", files[i].Get() );
			continue;
		}

		if ( hl2sb_dev_msgs.GetBool() )
		Msg( "[Lua]   %s\n", files[i].Get() );
		if ( luasrc_dofile( L, loadname ) > 0 )
			++nFailed;
		// HL2SB: a chunk that returns at top level would otherwise leave one
		// more value on the stack per file (AGENTS.md 5.4.2).
		lua_settop( L, nTop );
	}

	if ( nFailed > 0 )
		if ( hl2sb_dev_msgs.GetBool() )
		luasrc_LuaWarnMsgF( "[Lua] %s -> %d file(s), %d FAILED%s\n", path, files.Count(), nFailed, bRecurse ? " (recursive, A-Z)" : " (A-Z)" );
	else
		if ( hl2sb_dev_msgs.GetBool() )
		Msg( "[Lua] %s -> %d file(s)%s\n", path, files.Count(), bRecurse ? " (recursive, A-Z)" : " (A-Z)" );
}

/*
** HL2SB: error message handler that appends a traceback.  Experiment: Source does
** the same via Lua 5.4's luaL_traceback; on Lua 5.1 debug.traceback works as a
** message handler because handlers run before the stack is unwound.
** Without it an engine -> Lua dispatch that fails prints a bare message such as
** "attempt to index a number value" with no file and no line, which cannot be
** traced back to a script.
*/
static int luasrc_traceback (lua_State *L) {
  // HL2SB: build the traceback in C, NOT by calling debug.traceback.
  //
  // The previous version ran LUA from inside the error handler (lua_getglobal +
  // lua_call on debug.traceback), and an error handler is the one place that must
  // not need a healthy Lua stack: it runs while the stack is already in whatever
  // state produced the error.  The SCP-096 abort dump shows what that costs --
  // luaD_reallocstack sits directly under HL2SB_LuaPanic, i.e. the REPORT failed,
  // and all that survived was the original message ("attempt to call a nil
  // value") with no traceback and no file name.
  //
  // luaL_traceback is pure C: it walks the CallInfo chain and cannot raise.
  // Level 0 because this handler is not a CallInfo frame either -- 1 would skip
  // the topmost frame, which is the function that raised.
  // HL2SB (sbrust): GMod's AdvancedLuaErrorReporter runs first -- a
  // non-string error object (table/userdata/...) becomes
  // "<type> was given as Lua error!", the wording GMod's lua_shared uses,
  // and a number error converts like 5.1's lua_isstring path.  It either
  // keeps arg1 (already a string) or pushes the replacement on top, so the
  // traceback reads the value at -1 in both cases.
  AdvancedLuaErrorReporter( L );
  luaL_traceback( L, L, lua_tostring( L, -1 ), 0 );
  return 1;
}

static void HL2SB_PushTracebackHandler( lua_State *state )
{
  // GMod reuses a registry-held handler for protected engine calls. A fresh
  // lua_pushcfunction allocates a C closure and checks the GC on every call.
  static char registryKey;
  lua_pushlightuserdata( state, &registryKey );
  lua_rawget( state, LUA_REGISTRYINDEX );
  if ( lua_tocfunction( state, -1 ) == luasrc_traceback )
    return;

  lua_pop( state, 1 );
  lua_pushcfunction( state, luasrc_traceback );
  // The registry belongs to the realm and is shared by its coroutines.
  if ( lua_checkstack( state, 2 ) )
  {
    lua_pushlightuserdata( state, &registryKey );
    lua_pushvalue( state, -2 );
    lua_rawset( state, LUA_REGISTRYINDEX );
  }
}

static IHL2SBFrameProfile *s_pLuaFrameProfile;
static IHL2SBFrameProfileDetailed *s_pLuaFrameProfileDetailed;
static int s_nLuaFrameProfileDepth;
static int s_nLuaFrameProfileCalls;
static int s_nLuaFrameProfileErrors;

#ifdef CLIENT_DLL
static const bool s_bLuaProfileServer = false;
#else
static const bool s_bLuaProfileServer = true;
#endif

void HL2SB_LuaFrameProfileConnect( CreateInterfaceFn factory )
{
  s_pLuaFrameProfileDetailed = factory ? static_cast<IHL2SBFrameProfileDetailed *>(
    factory( HL2SB_FRAME_PROFILE_DETAILED_INTERFACE_VERSION, NULL ) ) : NULL;
  s_pLuaFrameProfile = s_pLuaFrameProfileDetailed;
  if ( !s_pLuaFrameProfile && factory )
    s_pLuaFrameProfile = static_cast<IHL2SBFrameProfile *>(
      factory( HL2SB_FRAME_PROFILE_INTERFACE_VERSION, NULL ) );
}

static int HL2SB_ProtectedLuaCall (lua_State *L, int nargs, int nresults, int errfunc,
                                   double *pInclusiveSeconds = NULL) {
  IHL2SBFrameProfile *pFrameProfile = s_pLuaFrameProfile;
  const bool bProfile = pFrameProfile && pFrameProfile->IsActive() && ThreadInMainThread();
  const bool bOuterProfile = bProfile && s_nLuaFrameProfileDepth == 0;
  const bool bTimeProtected = bOuterProfile || pInclusiveSeconds;
  const double flBridgeStart = bTimeProtected ? Plat_FloatTime() : 0.0;
  if ( bProfile )
  {
    ++s_nLuaFrameProfileDepth;
    if ( bOuterProfile )
    {
      s_nLuaFrameProfileCalls = 0;
      s_nLuaFrameProfileErrors = 0;
    }
    ++s_nLuaFrameProfileCalls;
  }
#ifdef CLIENT_DLL
  extern int HL2SB_LuaCameraScopeDepth();
  extern void HL2SB_UnwindLuaCameraScopes( lua_State *L, int depth );
  const int cameraDepth = HL2SB_LuaCameraScopeDepth();
#endif
  bool bInjectedHandler = false;

  if (errfunc == 0) {
    /* Place the handler below the function and its arguments so lua_pcall sees
    ** it, then remove it again so the caller's stack shape is unchanged.
    */
    HL2SB_PushTracebackHandler( L );
    lua_insert(L, -(nargs + 2));
    errfunc = lua_gettop(L) - nargs - 1;
    bInjectedHandler = true;
  }

  const double flVMStart = bOuterProfile ? Plat_FloatTime() : 0.0;
  int iError = lua_pcall(L, nargs, nresults, errfunc);
  const double flVMSeconds = bOuterProfile ? Plat_FloatTime() - flVMStart : 0.0;

  if (bInjectedHandler)
    lua_remove(L, errfunc);

  if (iError != 0) {
#ifdef CLIENT_DLL
    extern void HL2SB_AbortLuaMesh();
    HL2SB_AbortLuaMesh();
    HL2SB_UnwindLuaCameraScopes( L, cameraDepth );
#endif
    luasrc_report_error( L, lua_tostring( L, -1 ) );
    lua_pop(L, 1);
    /* HL2SB (2026-10-04): leave ONE nil behind when results were requested.
    ** The old "errors leave nothing" convention made the stack one slot
    ** SHORT of the promised shape, so every -1 reader after an erroring
    ** hook read the value below it - through the armed api_check that is
    ** a hard abort (the CalcView crash of 2026-10-04).  With the
    ** placeholder the shape is always "nresults slots, nil on error";
    ** the few callers that hand-balanced for the empty stack are
    ** adjusted in this same round. */
    if (nresults != 0)
      lua_pushnil(L);
  }
  const double flBridgeSeconds = bTimeProtected ? Plat_FloatTime() - flBridgeStart : 0.0;
  if ( pInclusiveSeconds )
    *pInclusiveSeconds = flBridgeSeconds;
  if ( bProfile )
  {
    s_nLuaFrameProfileErrors += ( iError != 0 );
    --s_nLuaFrameProfileDepth;
    if ( bOuterProfile )
    {
      // Time an outer call once and include reentrant calls in the counts.
      // The VM time includes Lua-invoked C functions and nested calls.
      pFrameProfile->RecordLuaCall( s_bLuaProfileServer, flBridgeSeconds,
                                    flVMSeconds, s_nLuaFrameProfileCalls, s_nLuaFrameProfileErrors );
    }
  }
  return iError;
}

static int HL2SB_DetailedLuaCall( IHL2SBFrameProfileDetailed &profile, lua_State *state,
                                  int nargs, int nresults, int errfunc,
                                  const char *kind, const char *name )
{
  char label[96];
  char source[MAX_PATH] = {};
  int line = 0;
  if ( kind && name )
    V_snprintf( label, sizeof( label ), "%s:%s", kind, name );
  else
    V_strncpy( label, "Lua callback", sizeof( label ) );

  // For GM hooks just label the known event. The immediate callee is the
  // dispatcher; its file would obscure the fact that this is an aggregate.
  if ( ( !kind || V_strcmp( kind, "GM" ) != 0 ) &&
       lua_isfunction( state, -( nargs + 1 ) ) && lua_checkstack( state, 1 ) )
  {
    lua_Debug info;
    lua_pushvalue( state, -( nargs + 1 ) );
    if ( lua_getinfo( state, ">S", &info ) && info.source && info.source[0] == '@' )
    {
      V_strncpy( source, info.source + 1, sizeof( source ) );
      line = info.linedefined;
    }
  }

  double elapsed = 0.0;
  const int result = HL2SB_ProtectedLuaCall( state, nargs, nresults, errfunc, &elapsed );
  profile.RecordLuaNamedCall( s_bLuaProfileServer, label, source[0] ? source : NULL,
    line, elapsed, 1 );
  return result;
}

LUA_API int luasrc_pcall_named( lua_State *L, int nargs, int nresults, int errfunc,
                                const char *kind, const char *name )
{
  IHL2SBFrameProfileDetailed *profile = s_pLuaFrameProfileDetailed;
  if ( profile && profile->IsDetailActive() && ThreadInMainThread() )
    return HL2SB_DetailedLuaCall( *profile, L, nargs, nresults, errfunc, kind, name );
  return HL2SB_ProtectedLuaCall( L, nargs, nresults, errfunc );
}

LUA_API int luasrc_pcall( lua_State *L, int nargs, int nresults, int errfunc )
{
  IHL2SBFrameProfileDetailed *profile = s_pLuaFrameProfileDetailed;
  if ( profile && profile->IsDetailActive() && ThreadInMainThread() )
    return HL2SB_DetailedLuaCall( *profile, L, nargs, nresults, errfunc, NULL, NULL );
  return HL2SB_ProtectedLuaCall( L, nargs, nresults, errfunc );
}

LUA_API void luasrc_print(lua_State *L, int narg) {
  lua_getglobal(L, "tostring");
  const char *s;
  lua_pushvalue(L, -1);  /* function to be called */
  lua_pushvalue(L, narg);   /* value to print */
  lua_call(L, 1, 1);
  s = lua_tostring(L, -1);  /* get result */
  Msg( " %d:\t%s\n", narg, s );
  lua_pop(L, 1);  /* pop result */
  lua_pop(L, 1);  /* pop function */
}

LUA_API void luasrc_dumpstack(lua_State *L) {
  int n = lua_gettop(L);  /* number of objects */
  int i;
  lua_getglobal(L, "tostring");
  for (i=1; i<=n; i++) {
	const char *s;
	lua_pushvalue(L, -1);  /* function to be called */
	lua_pushvalue(L, i);   /* value to print */
	lua_call(L, 1, 1);
	s = lua_tostring(L, -1);  /* get result */
	Msg( " %d:\t%s\n", i, s );
	lua_pop(L, 1);  /* pop result */
  }
  lua_pop(L, 1);  /* pop function */
}

/*
** HL2SB: a PROTECTED  t[key]  read -- see the declaration in luamanager.h.
**
** lua_getfield() from C is not a protected call.  A script table can answer
** through an __index metamethod, so "just reading a field" can RUN LUA, and an
** error raised there reaches lua_atpanic, which aborts the process with
**
**     attempt to call a nil value
**     stack traceback:            <- empty: the panic runs with no Lua frame left
**
** and no file and no line.  That is what every SCP-096 spawn did, through the
** ENT:Initialize() lookup in basescripted.cpp.
*/
static int luasrc_IndexHelper (lua_State *L)
{
	lua_gettable( L, 1 );		// [t][k] -> [t[k]]
	return 1;
}

LUA_API bool luasrc_PushScriptField (lua_State *L, int nTableIdx, const char *pszKey,
                                     bool *pbLookupErrored)
{
	if ( pbLookupErrored != NULL )
		*pbLookupErrored = false;

	if ( L == NULL || pszKey == NULL )
		return false;

	// The pushes below move the stack, so a relative index has to be resolved
	// first -- by the time lua_pushvalue() reads it, it would point elsewhere.
	if ( nTableIdx < 0 )
		nTableIdx = lua_gettop( L ) + 1 + nTableIdx;

	// Not a table at all (a stale reference yields whatever sits at that registry
	// index): answer nil rather than raising.  This is the old
	// "attempt to index a number value" abort, made harmless.
	if ( !lua_istable( L, nTableIdx ) )
	{
		lua_pushnil( L );
		return false;
	}

	lua_pushcfunction( L, luasrc_IndexHelper );		// [..][t][helper]
	lua_pushvalue( L, nTableIdx );					// [..][t][helper][t]
	lua_pushstring( L, pszKey );					// [..][t][helper][t][k]

		if ( luasrc_pcall( L, 2, 1, 0 ) != 0 )
		{
			// luasrc_pcall reported the error and left the nil placeholder
			// (2026-10-04): the caller still gets its value slot.
			if ( pbLookupErrored != NULL )
				*pbLookupErrored = true;

			return false;
		}

	return lua_isfunction( L, -1 ) ? true : false;
}

/*
** HL2SB: script-visible globals GMod guarantees before any entity/weapon script
** runs, installed once per load pass (both helpers are idempotent).
**
**   GAMEMODE      GMod always has it; HL2SB loads weapons/entities BEFORE
**                 luasrc_LoadGamemode(), so a stock GMod weapon that reads it at
**                 file scope --
**                     if ( GAMEMODE.Name == "Trouble in Terrorist Town" ) then
**                 (weapon_nyangun.lua line 59 does exactly that) --
**                 died with "attempt to index a nil value (global 'GAMEMODE')"
**                 and the SWEP was never registered.  The real table lands in
**                 luasrc_SetGamemode() a moment later.
**
**   timer.Destroy GMod's timer library has both Remove() and Destroy(); this
**                 fork's lua/includes/modules/timer.lua only has Remove, so
**                 weapon_nyangun's KillSounds() (called from Holster/OnRemove)
**                 raised "attempt to call a nil value (field 'Destroy')" and
**                 aborted the rest of the method.
*/
static void luasrc_EnsureGamemodeStub (lua_State *L)
{
	lua_getglobal( L, "GAMEMODE" );
	if ( lua_istable( L, -1 ) )
	{
		lua_pop( L, 1 );
	}
	else
	{
		lua_pop( L, 1 );
		lua_newtable( L );
		lua_setglobal( L, "GAMEMODE" );
	}

	lua_getglobal( L, "timer" );
	if ( lua_istable( L, -1 ) )
	{
		lua_getfield( L, -1, "Destroy" );
		const bool bMissing = lua_isnil( L, -1 ) != 0;
		lua_pop( L, 1 );

		if ( bMissing )
		{
			lua_getfield( L, -1, "Remove" );
			lua_setfield( L, -2, "Destroy" );
		}
	}
	lua_pop( L, 1 );
}

/*
** HL2SB: is this a flat "<name>.lua" entry (as opposed to a directory)?
** GMod loads BOTH layouts and so must this loader.
*/
static bool luasrc_IsFlatLuaFile (const char *pszName, char *pszClassName, size_t nClassNameLen)
{
	const int nLen = Q_strlen( pszName );
	if ( nLen <= 4 || Q_stricmp( pszName + nLen - 4, ".lua" ) != 0 )
		return false;

	Q_strncpy( pszClassName, pszName, MIN( (size_t)nLen - 3, nClassNameLen ) );
	pszClassName[ MIN( (size_t)nLen - 4, nClassNameLen - 1 ) ] = '\0';
	Q_strlower( pszClassName );

	return true;
}

/*
** HL2SB: remember WHICH Lua file a scripted class was loaded from.
**
** This is for the spawn menu's source sidebar (game/client/menu/sm_menu_list.cpp):
** it has to name the addon an entry comes from, and this loader is the only
** place that knows it.  The MOD-relative filename alone is NOT enough -- every
** mounted addon's script resolves to the same relative name ("lua/weapons/
** weapon_nyangun.lua") because mountaddons.cpp mounts each addon folder as its
** own MOD search path -- so the addon folder is folded back in from the file's
** absolute path: "addons/nyangun/lua/weapons/weapon_nyangun.lua".  A file that
** is not inside an addon keeps its plain relative name.
**
** The pair {className -> file} is exactly what the loaders already print with
** their "[Lua] weapon/entity '<x>' <- <path>" line, so this adds no new
** information, only a readable copy of it for the client menu.
*/
static CUtlDict< CUtlString, unsigned short > s_LuaClassScripts;

static void luasrc_NoteClassScript (const char *pszClassName, const char *pszFilename, const char *pszFullPath)
{
	if ( !pszClassName || !pszClassName[0] || !pszFilename || !pszFilename[0] )
		return;

	// Recorded once per process: the loader runs again on every map load and the
	// same class always comes from the same file, so a second insert would only
	// leak the strdup'd key.
	if ( s_LuaClassScripts.Find( pszClassName ) != s_LuaClassScripts.InvalidIndex() )
		return;

	char szKey[ MAX_PATH ];
	Q_strncpy( szKey, pszFilename, sizeof( szKey ) );
	szKey[ sizeof( szKey ) - 1 ] = '\0';

	// An already-qualified name needs no work.
	if ( Q_strnicmp( szKey, "addons/", 7 ) != 0 && pszFullPath && pszFullPath[0] )
	{
		char szFull[ MAX_PATH ];
		Q_strncpy( szFull, pszFullPath, sizeof( szFull ) );
		szFull[ sizeof( szFull ) - 1 ] = '\0';

		for ( char *p = szFull; *p; ++p )
		{
			if ( *p == '\\' )
				*p = '/';
		}

		char szLower[ MAX_PATH ];
		Q_strncpy( szLower, szFull, sizeof( szLower ) );
		szLower[ sizeof( szLower ) - 1 ] = '\0';
		Q_strlower( szLower );

		// The LAST "/addons/" is the mod's own addons folder -- an engine path
		// could contain such a component higher up.
		const char *pFound = NULL;
		for ( const char *p = szLower; ( p = Q_stristr( p, "/addons/" ) ) != NULL; ++p )
			pFound = p;

		if ( pFound )
		{
			// Take the folder name from the ORIGINAL path so its case survives
			// (the lowercased copy was only used to find the marker).
			const char *pFolder = szFull + ( pFound - szLower ) + 1 + 7;
			const char *pSlash = strchr( pFolder, '/' );
			int nFolderLen = pSlash ? (int)( pSlash - pFolder ) : Q_strlen( pFolder );

			if ( nFolderLen > (int)sizeof( szKey ) - 10 )
				nFolderLen = (int)sizeof( szKey ) - 10;

			if ( nFolderLen > 0 )
			{
				char szFolder[ MAX_PATH ];
				Q_memcpy( szFolder, pFolder, nFolderLen );
				szFolder[ nFolderLen ] = '\0';
				Q_snprintf( szKey, sizeof( szKey ), "addons/%s/%s", szFolder, pszFilename );
			}
		}
	}

	s_LuaClassScripts.Insert( pszClassName, CUtlString( szKey ) );
}

const char *luasrc_GetClassScriptFile (const char *pszClassName)
{
	if ( !pszClassName || !pszClassName[0] )
		return "";

	unsigned short i = s_LuaClassScripts.Find( pszClassName );
	if ( i == s_LuaClassScripts.InvalidIndex() )
		return "";

	return (const char *)s_LuaClassScripts[i];
}

/*
** HL2SB: one scripted entity, from whichever layout found it.
** GMod treats "lua/entities/<name>.lua" and "lua/entities/<name>/shared.lua" as
** the same entity class, so both paths funnel through here.
*/
//-----------------------------------------------------------------------------
// HL2SB: belt-and-suspenders for "the menu disabled an addon but it still
// loads".  MountAddons() skips the disabled folder when building search paths,
// and every loader here walks those same search paths -- but one stale or
// parallel mount brings the class up anyway.  This gates the RESOLVED path
// instead: anything under "<...>/addons/<disabled-name>/..." is skipped at
// load time, whatever mounted it.
//-----------------------------------------------------------------------------
static bool luasrc_PathInDisabledAddon (const char *fullpath)
{
  if ( fullpath == NULL || fullpath[0] == '\0' )
    return false;

  if ( HL2SB_IsDisabledWorkshopAddonPath( fullpath ) )
    return true;

  const char *p = fullpath;
  while ( ( p = Q_stristr( p, "addons" ) ) != NULL )
  {
    // the hit must be its own path segment: not the tail of "myaddons"
    if ( p != fullpath && p[-1] != '\\' && p[-1] != '/' )
    {
      ++p;
      continue;
    }

    const char *name = p + 6;
    if ( name[0] != '\\' && name[0] != '/' )
    {
      ++p;
      continue;
    }
    ++name;

    char addon[MAX_PATH];
    int n = 0;
    while ( name[n] != '\0' && name[n] != '\\' && name[n] != '/' && n < MAX_PATH - 1 )
    {
      addon[n] = name[n];
      ++n;
    }
    addon[n] = '\0';

    if ( addon[0] != '\0' && HL2SB_IsAddonDisabled( addon ) )
      return true;

    ++p;
  }

  return false;
}

// ===========================================================================
// HL2SB: SECOND-LEVEL nextbot base chains.
//
// scp049's zombie is
//     ENT.Base = "scp0492base"   ->   ENT.Base = "base_nextbot"
// and the directory scan is alphabetical: npc_scp_049-2.lua loads BEFORE
// scp0492base.lua, so at the moment the engine factory decision runs the base
// table is not registered yet and the chain cannot be walked.  Such classes
// are parked here and resolved at the end of luasrc_LoadEntities(); one that
// never resolves (no factory would have existed for it before either) falls
// back to the plain scripted-entity registration.
// ===========================================================================
static CUtlVector< CUtlString > s_PendingNextBotChains;

// scripted_ents.GetType( base ) in Lua walks Base through the registry by
// RECURSION -- and a cycle anywhere in it (an addon with ENT.Base == its own
// classname, two classes pointing at each other) recurses forever.  On this
// ARM64EC host a Lua raise is a hard fault (see undo.lua's note), so the walk
// is done here ITERATIVELY with a depth cap instead of calling into it.
// Answers the chain's Type via pszOut; "" means the chain ran into an
// unregistered base (or cycled past the cap) and says nothing about type.
static bool luasrc_BaseChainType (const char *pszBase, char *pszOut, size_t nOut)
{
	pszOut[0] = '\0';
	char szCurrent[255];
	Q_strncpy( szCurrent, pszBase, sizeof( szCurrent ) );

	for ( int i = 0; i < 32; ++i )
	{
#ifndef CLIENT_DLL
		if ( IsLuaNextBot( szCurrent ) )
		{
			// the engine already owns this link as a nextbot factory
			Q_strncpy( pszOut, "nextbot", nOut );
			return true;
		}
#endif

		const int nStack = lua_gettop( L );
		bool bStored = false;
		char szType[64] = "";
		char szNext[255] = "";
		lua_getglobal( L, "scripted_ents" );
		lua_getfield( L, -1, "GetStored" );
		if ( lua_isfunction( L, -1 ) )
		{
			lua_pushstring( L, szCurrent );
			if ( luasrc_pcall( L, 1, 1, 0 ) == 0 && lua_istable( L, -1 ) )
			{
				bStored = true;
				lua_getfield( L, -1, "type" );
				if ( lua_isstring( L, -1 ) )
					Q_strncpy( szType, lua_tostring( L, -1 ), sizeof( szType ) );
				lua_pop( L, 1 );
				if ( szType[0] == '\0' )
				{
					// the registry stores the class's own Type under .t as well
					lua_getfield( L, -1, "t" );
					if ( lua_istable( L, -1 ) )
					{
						lua_getfield( L, -1, "Type" );
						if ( lua_isstring( L, -1 ) )
							Q_strncpy( szType, lua_tostring( L, -1 ), sizeof( szType ) );
						lua_pop( L, 1 );
					}
					lua_pop( L, 1 );
				}
				lua_getfield( L, -1, "Base" );
				if ( lua_isstring( L, -1 ) )
					Q_strncpy( szNext, lua_tostring( L, -1 ), sizeof( szNext ) );
				lua_pop( L, 1 );
			}
		}
		lua_settop( L, nStack );

		if ( !bStored )
			return false;						// chain ends: unregistered base
		if ( szType[0] != '\0' )
		{
			Q_strncpy( pszOut, szType, nOut );
			return true;
		}
		if ( szNext[0] == '\0' )
			return false;						// no Base either: chain over
		Q_strncpy( szCurrent, szNext, sizeof( szCurrent ) );
	}
	return false;								// depth cap: treat as unknown
}

static void luasrc_ResolvePendingNextBotChains (void)
{
	bool bChanged = true;
	while ( bChanged )
	{
		bChanged = false;
		for ( int i = s_PendingNextBotChains.Count() - 1; i >= 0; --i )
		{
			const char *pszClass = s_PendingNextBotChains[i].Get();

			// EVERY Lua touched below restores the stack top before any
			// decision: this runs between the loader's own Lua frames, and a
			// leaked slot here derails the caller mid-init (the map-load freeze
			// of 2026-09-20 was exactly that -- the scripted_ents table of the
			// GetStored call was never popped, once per pending class).
			const int nBase = lua_gettop( L );

			char szBase[255] = "";
			lua_getglobal( L, "scripted_ents" );
			lua_getfield( L, -1, "GetStored" );
			if ( lua_isfunction( L, -1 ) )
			{
				lua_pushstring( L, pszClass );
				if ( luasrc_pcall( L, 1, 1, 0 ) == 0 && lua_istable( L, -1 ) )
				{
					lua_getfield( L, -1, "Base" );
					if ( lua_isstring( L, -1 ) )
						Q_strncpy( szBase, lua_tostring( L, -1 ), sizeof( szBase ) );
					lua_pop( L, 1 );
				}
			}
			lua_settop( L, nBase );

			char szType[64] = "";
			if ( szBase[0] != '\0' && luasrc_BaseChainType( szBase, szType, sizeof( szType ) ) )
			{
				if ( Q_stricmp( szType, "nextbot" ) == 0 )
				{
#ifndef CLIENT_DLL
					RegisterLuaNextBot( pszClass );
#endif
					s_PendingNextBotChains.Remove( i );
					bChanged = true;
					continue;
				}

				// a known PLAIN base: it was never going to be a nextbot
				RegisterScriptedEntity( pszClass );
				s_PendingNextBotChains.Remove( i );
				bChanged = true;
				continue;
			}
			// base still unknown: keep pending for the next pass

			lua_settop( L, nBase );
		}
	}
}

static void luasrc_LoadOneEntity (const char *filename, const char *className)
{
	char fullpath[ MAX_PATH ] = { 0 };

	if ( !filesystem->FileExists( filename, "MOD" ) )
		return;

	filesystem->RelativePathToFullPath( filename, "MOD", fullpath, sizeof( fullpath ) );

	if ( luasrc_PathInDisabledAddon( fullpath ) )
	{
		if ( hl2sb_dev_msgs.GetBool() )
		luasrc_LuaInfoMsgF( "[Lua] entity '%s' <- %s: addon is DISABLED - skipped\n", className, fullpath );
		return;
	}

	if ( hl2sb_dev_msgs.GetBool() )
	luasrc_LuaInfoMsgF( "[Lua] entity '%s' <- %s\n", className, fullpath );

	lua_newtable( L );
	char entDir[ MAX_PATH ];
	Q_snprintf( entDir, sizeof( entDir ), "entities/%s", className );
	lua_pushstring( L, entDir );
	lua_setfield( L, -2, "__folder" );
	lua_pushstring( L, LUA_BASE_ENTITY_CLASS );
	lua_setfield( L, -2, "__base" );
	lua_pushstring( L, LUA_BASE_ENTITY_FACTORY );
	lua_setfield( L, -2, "__factory" );
	lua_setglobal( L, "ENT" );

	const int result = luasrc_dofile( L, fullpath );
	if ( result != 0 )
	{
		// HL2SB: a failed entity script used to fail SILENTLY here -- no factory,
		// no registration, and the addon only saw "method is nil" at spawn time.
		if ( result != HL2SB_LUA_FILE_SKIPPED )
			luasrc_LuaErrorMsgF( "[HL2SB] entity '%s': script FAILED, no Lua class or factory registered (%s)\n",
				className, fullpath );
		lua_pushnil( L );
		lua_setglobal( L, "ENT" );
		return;
	}
	luasrc_NoteClassScript( className, filename, fullpath );

	// The Team Sandbox `entity` module is what the engine's own
	// CBaseScripted::LoadScriptedEntity() reads back -- without this registration
	// the factory exists but the instance has no Lua table.
	lua_getglobal( L, "entity" );
	if ( lua_istable( L, -1 ) )
	{
		lua_getfield( L, -1, "register" );
		if ( lua_isfunction( L, -1 ) )
		{
			lua_remove( L, -2 );
			lua_getglobal( L, "ENT" );
			lua_pushstring( L, className );
			// HL2SB: bReload = true.  entity.register skips when a class of the
			// same name is already registered; a fresh full load (init.lua after
			// shared.lua, or a console reload) must always overwrite, otherwise a
			// partial registration from any earlier pass freezes the class
			// without its ENT methods ("attempt to call a nil value (method
			// 'SetBlockID')" on minecraft_block).
			//
			// nargs here MUST match the pushed arguments: the first version of
			// this change raised luasrc_pcall's nargs to 3 without pushing the
			// third value, so the traceback handler was lua_inserted at an
			// out-of-stack index and every entity load ended in an unprotected
			// Lua panic ("attempt to call a nil value", empty traceback) right
			// after the "[Lua] entity 'cod-c4' <-" line -- a deterministic crash
			// at every map load.
			lua_pushboolean( L, 1 );   // bReload: the fresh load always wins
			luasrc_pcall( L, 3, 0, 0 );
		}
		else
		{
			lua_pop( L, 2 );
		}
	}
	else
	{
		lua_pop( L, 1 );
	}

	// GMod's own registry (scripted_ents.Get / GetSpawnable / baseclass.Set).
	// GMod's engine calls this for every lua/entities/* file, and framework code
	// (duplicator.Allow, baseclass.Set) reads it back.  Failure is not fatal:
	// the engine factory below is what actually spawns the entity.
	lua_getglobal( L, "scripted_ents" );
	if ( lua_istable( L, -1 ) )
	{
		lua_getfield( L, -1, "Register" );
		if ( lua_isfunction( L, -1 ) )
		{
			lua_remove( L, -2 );
			lua_getglobal( L, "ENT" );

			// HL2SB: scripted_ents.Register() warns "has an invalid base entity!"
			// for anything that has neither Base nor one of GMod's Type keys
			// (anim/point/brush/filter) -- which is every Team Sandbox style script
			// here, because those carry __base/__factory instead (set above).
			//
			// The warning itself is noise, but what it implies is not: with no base
			// the entity table inherits nothing, so baseclass.Set() hands out a
			// table without this fork's scripted-entity methods.  Point Base at
			// __base so the registry sees a real base; a script that declared its
			// own Base (or Type) is left exactly as it was.
			lua_getfield( L, -1, "Base" );
			lua_getfield( L, -2, "Type" );
			const bool bHasBase = !lua_isnil( L, -2 );
			const bool bHasType = !lua_isnil( L, -1 );
			lua_pop( L, 2 );

			if ( !bHasBase && !bHasType )
			{
				lua_getfield( L, -1, "__base" );
				if ( lua_isstring( L, -1 ) )
					lua_setfield( L, -2, "Base" );   // pops __base
				else
					lua_pop( L, 1 );
			}

			lua_pushstring( L, className );
			luasrc_pcall( L, 2, 0, 0 );
		}
		else
		{
			lua_pop( L, 2 );
		}
	}
	else
	{
		lua_pop( L, 1 );
	}

	// Register the engine entity factory when the script asked for one.
	lua_getglobal( L, "ENT" );
	if ( lua_istable( L, -1 ) )
	{
		// HL2SB GMod compat: GMod nextbot addons do NOT name this fork's
		// __factory - they say, exactly as the wiki documents,
		//
		//     ENT.Base = "base_nextbot"      (and base_nextbot sets Type = "nextbot")
		//
		// and the base chain is only merged into an INSTANCE's table later, by
		// scripted_ents.Get()/baseclass.Set() (scripted_ents.lua:160-194 - it
		// walks Base with TableInherit).  This code reads the class table at LOAD
		// time, so without the test below every addon nextbot (SCP-096 included)
		// was registered as a plain CBaseAnimating scripted entity: no INextBot,
		// no locomotion, no BehaveUpdate - a bot that just stands there.
		//
		// This is also why ENT.Base matters here and not ENT.Type alone:
		// the addon only sets Base, and Type comes from OUR base_nextbot script.
		bool bIsNextBot = false;

		lua_getfield( L, -1, "Base" );
		if ( lua_isstring( L, -1 ) && Q_stricmp( lua_tostring( L, -1 ), "base_nextbot" ) == 0 )
			bIsNextBot = true;
		lua_pop( L, 1 );

		if ( !bIsNextBot )
		{
			lua_getfield( L, -1, "Type" );
			if ( lua_isstring( L, -1 ) && Q_stricmp( lua_tostring( L, -1 ), "nextbot" ) == 0 )
				bIsNextBot = true;
			lua_pop( L, 1 );
		}

#ifndef CLIENT_DLL
		// HL2SB: the class itself says neither -- walk the Base chain through the
		// Lua registry -- iteratively, see luasrc_BaseChainType.  A base
		// that has not loaded yet parks the class for
		// luasrc_ResolvePendingNextBotChains() at the end of the directory scan.
		bool bDeferNextBotChain = false;
		if ( !bIsNextBot )
		{
			lua_getfield( L, -1, "Base" );
			if ( lua_isstring( L, -1 ) )
			{
				const char *pszBase = lua_tostring( L, -1 );
				char szBaseType[64] = "";
				if ( luasrc_BaseChainType( pszBase, szBaseType, sizeof( szBaseType ) ) )
				{
					if ( Q_stricmp( szBaseType, "nextbot" ) == 0 )
						bIsNextBot = true;
				}
				else if ( Q_stricmp( pszBase, "base_anim" ) != 0
					&& Q_stricmp( pszBase, "base_ai" ) != 0
					&& Q_stricmp( pszBase, "base_point" ) != 0
					&& Q_stricmp( pszBase, "base_brush" ) != 0
					&& Q_stricmp( pszBase, "base_filter" ) != 0
					&& Q_stricmp( pszBase, "base_entity" ) != 0
					// HL2SB (2026-09-20, Nuke Pack): GMod's plain scripted-entity
					// base -- entity.lua's GMOD_BASE_ALIASES already maps it onto
					// prop_scripted.  Missing from this list, every ENT.Base =
					// "base_gmodentity" class parked in s_PendingNextBotChains,
					// the resolver never matched the unknown base, and the class
					// ended up with NO engine factory at all ("gm_spawn: no such
					// class") while sent_tnt (no Base line) spawned fine.
					&& Q_stricmp( pszBase, "base_gmodentity" ) != 0 )
				{
					// base not registered yet, and not one of the plain GMod
					// bases that can never be a nextbot
					bDeferNextBotChain = true;
				}
			}
			lua_pop( L, 1 );
		}

		if ( bDeferNextBotChain )
		{
			// Register NOTHING now: the engine factory dictionary refuses a
			// correction once a plain factory owns the name, so the decision has
			// to wait until the whole scan has run and the chain resolves.
			s_PendingNextBotChains.AddToTail( className );
			lua_pop( L, 1 );
			lua_pushnil( L );
			lua_setglobal( L, "ENT" );
			return;
		}
#endif

		if ( bIsNextBot )
		{
#ifndef CLIENT_DLL
			// Server only: the client half of a nextbot is C_NextBotCombatCharacter,
			// reached through DT_NextBot, not through a per-class client entry.
			RegisterLuaNextBot( className );
#endif
			lua_pop( L, 1 );
			lua_pushnil( L );
			lua_setglobal( L, "ENT" );
			return;
		}

		lua_getfield( L, -1, "__factory" );
		if ( lua_isstring( L, -1 ) )
		{
			const char *pszClassname = lua_tostring( L, -1 );
			if (Q_strcmp(pszClassname, "CBaseAnimating") == 0)
				RegisterScriptedEntity( className );
#ifndef CLIENT_DLL
			else if (Q_strcmp(pszClassname, "CBaseTrigger") == 0)
				RegisterScriptedTrigger( className );
#endif
		}
		lua_pop( L, 2 );
	}
	else
	{
		lua_pop( L, 1 );
	}

	lua_pushnil( L );
	lua_setglobal( L, "ENT" );
}

static void luasrc_ClassScriptRoot( const char *path, const char *kind,
                                  char *root, int size )
{
  const char *prefix = path ? path : "";
  const int length = Q_strlen( prefix );
  const bool canonical = length >= 9 &&
    !Q_strnicmp( prefix, "gamemodes/", 10 ) &&
    !Q_stricmp( prefix + length - 9, "entities/" );
  Q_snprintf( root, size, "%s%s%s", prefix, canonical ? "" : "lua/", kind );
}

void luasrc_LoadEntities (const char *path)
{
	FileFindHandle_t fh;

	if ( !path )
	{
		path = "";
	}

	luasrc_EnsureGamemodeStub( L );

	char scriptRoot[ MAX_PATH ];
	luasrc_ClassScriptRoot( path, "entities", scriptRoot, sizeof( scriptRoot ) );
	char root[ MAX_PATH ] = { 0 };

	char filename[ MAX_PATH ] = { 0 };
	char className[ 255 ] = { 0 };

	Q_snprintf( root, sizeof( root ), "%s/*", scriptRoot );

	char const *fn = g_pFullFileSystem->FindFirstEx( root, "MOD", &fh );
	while ( fn )
	{
		Q_strcpy( className, fn );
		Q_strlower( className );
		if ( fn[0] != '.' )
		{
			if ( g_pFullFileSystem->FindIsDirectory( fh ) )
			{
#ifdef CLIENT_DLL
				Q_snprintf( filename, sizeof( filename ), "%s/%s/cl_init.lua", scriptRoot, className );
#else
				Q_snprintf( filename, sizeof( filename ), "%s/%s/init.lua", scriptRoot, className );
#endif
				// GMod compatibility: scripted entities that ship only
				// shared.lua must still load.
				if ( !filesystem->FileExists( filename, "MOD" ) )
				{
					Q_snprintf( filename, sizeof( filename ), "%s/%s/shared.lua", scriptRoot, className );
				}
				luasrc_LoadOneEntity( filename, className );
			}
			else if ( luasrc_IsFlatLuaFile( fn, className, sizeof( className ) ) )
			{
				// GMod: "lua/entities/<name>.lua" is a complete scripted entity,
				// registered under the file's basename.
				Q_snprintf( filename, sizeof( filename ), "%s/%s", scriptRoot, fn );
				luasrc_LoadOneEntity( filename, className );
			}
		}

		fn = g_pFullFileSystem->FindNext( fh );
	}
	g_pFullFileSystem->FindClose( fh );

	// HL2SB: the scan for this search path is done -- any ENT.Base chain that
	// was parked mid-scan can now be walked (the base file has loaded by now),
	// so decide the parked classes' real factories.  scp049's npc_scp_049-2 is
	// exactly this case: npc_* < scp_* alphabetically, so the zombie class used
	// to bind as a plain CBaseScripted with no locomotion and no behaviour.
	luasrc_ResolvePendingNextBotChains();
}

//-----------------------------------------------------------------------------
// HL2SB (2026-09-21): build the baseclass registry.  GMod calls
// scripted_ents.OnLoaded() / weapons.OnLoaded() once every entity script has
// run -- its own comment is "once all the scripts are loaded we can set up the
// baseclass ... because load order could cause some entities to load before
// their bases" -- and every DEFINE_BASECLASS depends on it.  The registration
// used to live only in gmod_compatibility/sh_init.lua behind a
// "PostEntitiesLoaded" hook that NOTHING ever dispatched, so the registry
// stayed empty forever and every BaseClass was a fresh empty table:
// BaseClass.Initialize silently skipped, SCP173_Initialized never set, the
// statue brain-dead.
//
// The callers therefore run it at the far end of the loader sequence (after
// weapons, entities and effects), on both realms, plus lua_reloadents.
//-----------------------------------------------------------------------------
void luasrc_RunEntsOnLoaded ( void )
{
	const char *modules[] = { "scripted_ents", "weapons" };
	for ( int i = 0; i < ARRAYSIZE( modules ); ++i )
	{
		lua_getglobal( L, modules[i] );
		if ( lua_istable( L, -1 ) )
		{
			lua_getfield( L, -1, "OnLoaded" );
			if ( lua_isfunction( L, -1 ) )
			{
				lua_remove( L, -2 );
				luasrc_pcall( L, 0, 0, 0 );
			}
			else
			{
				lua_pop( L, 2 );
			}
		}
		else
		{
			lua_pop( L, 1 );
		}
	}
	const int top = lua_gettop( L );
	lua_getglobal( L, "weapons" );
	if ( lua_istable( L, -1 ) )
	{
		lua_getfield( L, -1, "GetList" );
		if ( lua_isfunction( L, -1 ) && luasrc_pcall( L, 0, 1, 0 ) == 0 && lua_istable( L, -1 ) )
		{
			const int list = lua_gettop( L );
			lua_pushnil( L );
			while ( lua_next( L, list ) != 0 )
			{
				if ( lua_istable( L, -1 ) )
				{
					lua_getfield( L, -1, "ClassName" );
					if ( lua_type( L, -1 ) == LUA_TSTRING )
					{
						const char *name = lua_tostring( L, -1 );
						if ( name[0] && Q_strlen( name ) < MAX_WEAPON_STRING )
							RegisterScriptedWeapon( name );
					}
					lua_pop( L, 1 );
				}
				lua_pop( L, 1 );
			}
		}
	}
	lua_settop( L, top );
}

/*
** HL2SB: one SWEP, from whichever layout found it.
**
** GMod treats "lua/weapons/<name>.lua" and "lua/weapons/<name>/shared.lua" as the
** same weapon, so both paths funnel through here and a flat file behaves exactly
** like <name>/shared.lua -- same initial tables and folder, same
** weapons.Register() call, same log line.
*/
static void luasrc_LoadOneWeapon (const char *filename, const char *className)
{
	char fullpath[ MAX_PATH ] = { 0 };

	if ( !filesystem->FileExists( filename, "MOD" ) )
		return;

	filesystem->RelativePathToFullPath( filename, "MOD", fullpath, sizeof( fullpath ) );

	if ( luasrc_PathInDisabledAddon( fullpath ) )
	{
		if ( hl2sb_dev_msgs.GetBool() )
		luasrc_LuaInfoMsgF( "[Lua] weapon '%s' <- %s: addon is DISABLED - skipped\n", className, fullpath );
		return;
	}

	// HL2SB: say which script a weapon was built from, and from which file on
	// disk.  The loader used to be silent here, so "did an addon's SWEP actually
	// get picked up?" could only be answered by walking the file system by hand --
	// and GMod compatibility regressions are exactly the kind of thing that has
	// to be checkable from the log.
	if ( hl2sb_dev_msgs.GetBool() )
	Msg( "[Lua] weapon '%s' <- %s\n", className, fullpath );

	// Keep the class definition independent of its base. The original weapons
	// registry resolves Base after all class files have been registered.
	lua_newtable( L );
	lua_newtable( L );
	lua_setfield( L, -2, "Primary" );
	lua_newtable( L );
	lua_setfield( L, -2, "Secondary" );

	char entDir[ MAX_PATH ];
	Q_snprintf( entDir, sizeof( entDir ), "weapons/%s", className );
	lua_pushstring( L, entDir );
	lua_setfield( L, -2, "__folder" );
	// HL2SB: GMod stamps SWEP.Folder on every scripted weapon -- the original
	// tool framework globs SWEP.Folder .. "/stools/*.lua" (stool.lua), so a nil
	// Folder takes every stool down with it.  Same string as __folder.
	lua_pushstring( L, entDir );
	lua_setfield( L, -2, "Folder" );
	// HL2SB GMod compat (2026-09-24): SWEP.ClassName -- GMod stamps the class
	// name onto every SWEP table; a grenade SWEP strips itself with
	// owner:StripWeapon( self.ClassName ) and reads nil without it.
	lua_pushstring( L, className );
	lua_setfield( L, -2, "ClassName" );
	lua_setglobal( L, "SWEP" );
	if ( luasrc_dofile( L, fullpath ) == 0 )
	{
		luasrc_NoteClassScript( className, filename, fullpath );
		lua_getglobal( L, "SWEP" );
		const int definition = lua_gettop( L );
		lua_getglobal( L, "weapons" );
		if ( lua_istable( L, -1 ) )
		{
			lua_getfield( L, -1, "Register" );
			if ( lua_isfunction( L, -1 ) )
			{
				lua_remove( L, -2 );
				lua_pushvalue( L, definition );
				lua_pushstring( L, className );
				luasrc_pcall( L, 2, 0, 0 );

				// Register may veto or change the class name. Only create a native
				// factory when this exact definition is in the original registry.
				lua_getfield( L, definition, "ClassName" );
				char registeredName[ MAX_WEAPON_STRING ] = "";
				if ( lua_type( L, -1 ) == LUA_TSTRING )
					Q_strncpy( registeredName, lua_tostring( L, -1 ), sizeof( registeredName ) );
				lua_pop( L, 1 );
				lua_getglobal( L, "weapons" );
				lua_getfield( L, -1, "GetStored" );
				lua_remove( L, -2 );
				if ( lua_isfunction( L, -1 ) && registeredName[0] )
				{
					lua_pushstring( L, registeredName );
					luasrc_pcall( L, 1, 1, 0 );
					const bool registered = lua_rawequal( L, definition, -1 ) != 0;
					lua_pop( L, 1 );
					if ( registered ) RegisterScriptedWeapon( registeredName );
				}
				else
				{
					lua_pop( L, 1 );
				}
			}
			else
			{
				lua_pop( L, 2 );
			}
		}
		else
		{
			lua_pop( L, 1 );
		}
		lua_pop( L, 1 );
	}
	lua_pushnil( L );
	lua_setglobal( L, "SWEP" );
}

void luasrc_LoadWeapons (const char *path)
{
	FileFindHandle_t fh;

	if ( !path )
	{
		path = "";
	}

	luasrc_EnsureGamemodeStub( L );

	char scriptRoot[ MAX_PATH ];
	luasrc_ClassScriptRoot( path, "weapons", scriptRoot, sizeof( scriptRoot ) );
	char root[ MAX_PATH ] = { 0 };

	char filename[ MAX_PATH ] = { 0 };
	char className[ MAX_WEAPON_STRING ] = { 0 };

	Q_snprintf( root, sizeof( root ), "%s/*", scriptRoot );

	char const *fn = g_pFullFileSystem->FindFirstEx( root, "MOD", &fh );
	while ( fn )
	{
		Q_strcpy( className, fn );
		Q_strlower( className );
		if ( fn[0] != '.' )
		{
			if ( g_pFullFileSystem->FindIsDirectory( fh ) )
			{
#ifdef CLIENT_DLL
				Q_snprintf( filename, sizeof( filename ), "%s/%s/cl_init.lua", scriptRoot, className );
#else
				Q_snprintf( filename, sizeof( filename ), "%s/%s/init.lua", scriptRoot, className );
#endif
				// GMod compatibility: SWEPs that ship only shared.lua (no
				// init.lua / cl_init.lua) must still load.
				if ( !filesystem->FileExists( filename, "MOD" ) )
				{
					Q_snprintf( filename, sizeof( filename ), "%s/%s/shared.lua", scriptRoot, className );
				}
				luasrc_LoadOneWeapon( filename, className );
			}
			else if ( luasrc_IsFlatLuaFile( fn, className, sizeof( className ) ) )
			{
				// GMod: "lua/weapons/<name>.lua" is a complete SWEP, registered
				// under the file's basename.  HL2SB used to skip these entirely,
				// so a flat SWEP did nothing at all and said nothing about it.
				Q_snprintf( filename, sizeof( filename ), "%s/%s", scriptRoot, fn );
				luasrc_LoadOneWeapon( filename, className );
			}
		}

		fn = g_pFullFileSystem->FindNext( fh );
	}
	g_pFullFileSystem->FindClose( fh );
}

/*
** HL2SB: GMod's lua/effects/<name>.lua loader.
**
** Effects are CLIENT ONLY (GMod's Lua Loading Order lists effects/ in the client
** column, and a Lua effect is nothing but a table of Init/Think/Render methods
** run by the client's renderer).
**
** This was written long ago and left commented out because "it might load
** something twice" -- it cannot: nothing else in this engine ever walks
** LUA_PATH_EFFECTS (the folder passes cover includes/, game/ and autorun/ only),
** so a file is reached exactly once per call and the call sites are the level
** init plus the per-gamemode content pass, exactly like weapons/entities.
**
** Each file is run with a fresh global EFFECT table (GMod's contract) which is
** then handed to effects.Register(EFFECT, name) and kept in the engine-side
** template registry the effect spawner reads.
*/
void luasrc_LoadEffects (const char *path)
{
#ifdef CLIENT_DLL
	FileFindHandle_t fh;

	if ( !path )
	{
		path = "";
	}

	char scriptRoot[ MAX_PATH ];
	luasrc_ClassScriptRoot( path, "effects", scriptRoot, sizeof( scriptRoot ) );
	char root[ MAX_PATH ] = { 0 };
	char filename[ MAX_PATH ] = { 0 };
	char fullpath[ MAX_PATH ] = { 0 };
	char className[ 255 ] = { 0 };

	Q_snprintf( root, sizeof( root ), "%s/*", scriptRoot );

	char const *fn = g_pFullFileSystem->FindFirstEx( root, "MOD", &fh );
	while ( fn )
	{
		// HL2SB (2026-09-20, Nuke Pack): GMod's STANDARD effect layout is a
		// FOLDER per effect -- lua/effects/nuke_blastwave/init.lua -- and the
		// flat-file branch below skipped every directory, so addon effects never
		// registered ("no Lua effect template for 'nuke_effect_ground'" while the
		// bomb killed everything around it -- explosion with no visual).  A
		// directory becomes an effect named after the folder, loaded from
		// <dir>/init.lua, exactly like GMod.
		char szDirFile[ MAX_PATH ] = { 0 };
		if ( fn[0] != '.' && g_pFullFileSystem->FindIsDirectory( fh ) )
		{
			// A directory IS the effect name (GMod's wiki layout
			// lua/effects/<name>/init.lua) -- the name has no ".lua" suffix, so
			// luasrc_IsFlatLuaFile must NOT gate this branch (the first version
			// did, directories were still skipped, and nuke_effect_ground stayed
			// unregistered).  Only requirements: not hidden, and init.lua exists.
			bool bIsDirEffect = false;
			Q_snprintf( szDirFile, sizeof( szDirFile ), "%s/%s/init.lua", scriptRoot, fn );
			if ( filesystem->FileExists( szDirFile, "MOD" ) )
				bIsDirEffect = true;

			if ( bIsDirEffect )
			{
				Q_snprintf( filename, sizeof( filename ), "%s", szDirFile );
				filesystem->RelativePathToFullPath( filename, "MOD", fullpath, sizeof( fullpath ) );

				if ( luasrc_PathInDisabledAddon( fullpath ) )
				{
					if ( hl2sb_dev_msgs.GetBool() )
					luasrc_LuaInfoMsgF( "[Lua] effect '%s' <- %s: addon is DISABLED - skipped\n", fn, fullpath );
				}
				else
				{
					luasrc_LuaInfoMsgF( "[Lua] effect '%s' <- %s\n", fn, fullpath );

					lua_newtable( L );
					char effDir[ MAX_PATH ];
					Q_snprintf( effDir, sizeof( effDir ), "effects/%s", fn );
					lua_pushstring( L, effDir );
					lua_setfield( L, -2, "__folder" );
					lua_setglobal( L, "EFFECT" );

					const int result = luasrc_dofile( L, fullpath );
					if ( result == 0 )
					{
						lua_getglobal( L, "effects" );
						if ( lua_istable( L, -1 ) )
						{
							lua_getfield( L, -1, "Register" );
							if ( lua_isfunction( L, -1 ) )
							{
								lua_remove( L, -2 );
								lua_getglobal( L, "EFFECT" );
								lua_pushstring( L, fn );
								luasrc_pcall( L, 2, 0, 0 );
							}
							else
							{
								lua_pop( L, 2 );
							}
						}
						else
						{
							lua_pop( L, 1 );
						}
					}
					else if ( result != HL2SB_LUA_FILE_SKIPPED )
					{
						lua_pop( L, 1 );   // the error object luasrc_dofile left
					}
				}
			}

			// the flat-file branch below must not see directories
			fn = g_pFullFileSystem->FindNext( fh );
			continue;
		}

		if ( fn[0] != '.' && !g_pFullFileSystem->FindIsDirectory( fh )
		     && luasrc_IsFlatLuaFile( fn, className, sizeof( className ) ) )
		{
			Q_snprintf( filename, sizeof( filename ), "%s/%s", scriptRoot, fn );
			if ( filesystem->FileExists( filename, "MOD" ) )
			{
				filesystem->RelativePathToFullPath( filename, "MOD", fullpath, sizeof( fullpath ) );

				if ( luasrc_PathInDisabledAddon( fullpath ) )
				{
					if ( hl2sb_dev_msgs.GetBool() )
					luasrc_LuaInfoMsgF( "[Lua] effect '%s' <- %s: addon is DISABLED - skipped\n", className, fullpath );
					continue;
				}

				luasrc_LuaInfoMsgF( "[Lua] effect '%s' <- %s\n", className, fullpath );

				lua_newtable( L );
				char effDir[ MAX_PATH ];
				Q_snprintf( effDir, sizeof( effDir ), "effects/%s", className );
				lua_pushstring( L, effDir );
				lua_setfield( L, -2, "__folder" );
				lua_setglobal( L, "EFFECT" );

				if ( luasrc_dofile( L, fullpath ) == 0 )
				{
					// effects.Register(EFFECT, name) -- GMod's own library.
					lua_getglobal( L, "effects" );
					if ( lua_istable( L, -1 ) )
					{
						lua_getfield( L, -1, "Register" );
						if ( lua_isfunction( L, -1 ) )
						{
							lua_remove( L, -2 );
							lua_getglobal( L, "EFFECT" );
							lua_pushstring( L, className );
							luasrc_pcall( L, 2, 0, 0 );
						}
						else
						{
							lua_pop( L, 2 );
						}
					}
					else
					{
						lua_pop( L, 1 );
					}

					// Keep the template where the engine's effect spawner can
					// find it.  It cannot use effects.Create(): that function
					// ends in table.Merge( NewEffect, EffectList["base"] ), and
					// this engine's table.Merge() raises "bad argument #1 to
					// 'for iterator'" on a nil source because no "base" effect is
					// ever registered here.  Copying the template is what
					// effects.Create() is for anyway.
					lua_getglobal( L, "__hl2sb_lua_effects" );
					if ( !lua_istable( L, -1 ) )
					{
						lua_pop( L, 1 );
						lua_newtable( L );
						lua_pushvalue( L, -1 );
						lua_setglobal( L, "__hl2sb_lua_effects" );
					}
					int nRegistry = lua_gettop( L );
					lua_getglobal( L, "EFFECT" );
					if ( lua_istable( L, -1 ) )
					{
						lua_pushstring( L, className );
						lua_pushvalue( L, -2 );
						lua_rawset( L, nRegistry );
					}
					lua_pop( L, 2 );
				}

				lua_pushnil( L );
				lua_setglobal( L, "EFFECT" );
			}
		}

		fn = g_pFullFileSystem->FindNext( fh );
	}
	g_pFullFileSystem->FindClose( fh );
#endif // CLIENT_DLL
}

bool luasrc_LoadGamemode (const char *gamemode) {
  char *contentPath = !Q_stricmp( gamemode, LUA_BASE_GAMEMODE ) ? baseContentSearchPath : contentSearchPath;
  if ( !contentPath[0] ) {
#ifdef CLIENT_DLL
    const char *gamePath = engine->GetGameDirectory();
#else
    char gamePath[ MAX_PATH ];
    engine->GetGameDir( gamePath, sizeof( gamePath ) );
#endif
    Q_snprintf( contentPath, MAX_PATH, "%s/gamemodes/%s/content", gamePath, gamemode );
    filesystem->AddSearchPath( contentPath, "MOD" );
    filesystem->AddSearchPath( contentPath, "GAME" );
  }
#ifdef CLIENT_DLL
  if ( vgui::surface() && !Q_stricmp( gamemode, ::gamemode.GetString() ) ) {
    FileFindHandle_t find;
    const char *font = filesystem->FindFirstEx( "resource/fonts/*.ttf", "GAME", &find );
    while ( font ) {
      if ( font[0] != '.' && !filesystem->FindIsDirectory( find ) ) {
        char name[ MAX_PATH ];
        Q_snprintf( name, sizeof( name ), "resource/fonts/%s", font );
        vgui::surface()->AddCustomFontFile( NULL, name );
      }
      font = filesystem->FindNext( find );
    }
    if ( find != FILESYSTEM_INVALID_FIND_HANDLE ) filesystem->FindClose( find );
  }
#endif
  lua_newtable(L);
  lua_pushstring(L, "__folder");
  char gamemodepath[MAX_PATH];
  Q_snprintf( gamemodepath, sizeof( gamemodepath ), "gamemodes/%s", gamemode );
  lua_pushstring(L, gamemodepath);
  lua_settable(L, -3);
  lua_pushstring( L, gamemodepath );
  lua_setfield( L, -2, "Folder" );
  lua_pushstring( L, gamemode );
  lua_setfield( L, -2, "FolderName" );
  lua_setglobal(L, "GM");
  char filename[MAX_PATH];
  char fullpath[MAX_PATH];
#ifdef CLIENT_DLL
  Q_snprintf( filename, sizeof( filename ), "%s/gamemode/cl_init.lua", gamemodepath );
#else
  Q_snprintf( filename, sizeof( filename ), "%s/gamemode/init.lua", gamemodepath );
#endif
  if ( filesystem->FileExists( filename, "MOD" ) )
  {
    filesystem->RelativePathToFullPath( filename, "MOD", fullpath, sizeof( fullpath ) );
	if (luasrc_dofile(L, fullpath) == 0) {
	  lua_getglobal(L, "gamemode");
	  lua_getfield(L, -1, "Register");
	  lua_remove(L, -2);
	  lua_getglobal(L, "GM");
	  lua_pushstring(L, gamemode);
	  lua_getfield(L, -2, "__base");
	  if (lua_isnoneornil(L, -1) && Q_strcmp(gamemode, LUA_BASE_GAMEMODE) != 0) {
	    lua_pop(L, 1);
		lua_pushstring(L, LUA_BASE_GAMEMODE);
	  }
	  const bool registered = luasrc_pcall(L, 3, 0, 0) == 0;
	  lua_pushnil(L);
	  lua_setglobal(L, "GM");
	  return registered;
	}
	else
	{
	  lua_pushnil(L);
	  lua_setglobal(L, "GM");
	  Warning( "ERROR: Attempted to load an invalid gamemode!\n" );
	  return false;
	}
  }
  else
  {
    lua_pushnil(L);
	lua_setglobal(L, "GM");
	Warning( "ERROR: Attempted to load an invalid gamemode!\n" );
    return false;
  }
}

static char s_NativeGamemodeHookKey;

bool HL2SB_PushNativeGamemodeHook( lua_State *state, const char *name )
{
  lua_checkstack( state, 16 );
  lua_pushlightuserdata( state, &s_NativeGamemodeHookKey );
  lua_rawget( state, LUA_REGISTRYINDEX );
  if ( !lua_isfunction( state, -1 ) )
  {
    lua_pop( state, 1 );
    return false;
  }
  lua_pushstring( state, name );
  lua_getglobal( state, "_GAMEMODE" );
  return true;
}

bool luasrc_SetGamemode (const char *gamemode) {
  lua_getglobal(L, "gamemode");
  if (lua_istable(L, -1)) {
    lua_getfield(L, -1, "Get");
	if (lua_isfunction(L, -1)) {
	  lua_remove(L, -2);
	  lua_pushstring(L, gamemode);
	  luasrc_pcall(L, 1, 1, 0);
	  lua_setglobal(L, "_GAMEMODE");
	  // HL2SB: GMod scripts refer to the gamemode table as GAMEMODE.
	  lua_getglobal(L, "_GAMEMODE");
	  lua_setglobal(L, "GAMEMODE");
	  // The native gamemode keeps its dispatcher when the gamemode is selected.
	  // hook.Add/Remove still update the table held by that Lua closure.
	  lua_getglobal( L, "hook" );
	  if ( lua_istable( L, -1 ) )
	  {
	    lua_pushlightuserdata( L, &s_NativeGamemodeHookKey );
	    lua_getfield( L, -2, "Call" );
	    lua_rawset( L, LUA_REGISTRYINDEX );
	  }
	  lua_pop( L, 1 );
	  lua_pushstring(L, gamemode);
	  lua_setglobal(L, "GAMEMODE_NAME");
	  // HL2SB: the base gamemode's content directory is shared by every
	  // gamemode (GMod keeps its base entities in gamemodes/base/entities), so
	  // mount and scan it first - the active gamemode still wins on collisions.
	  {
	    char baseLoadPath[MAX_PATH];
	    Q_snprintf( baseLoadPath, sizeof( baseLoadPath ), "gamemodes/%s/content/", LUA_BASE_GAMEMODE );
	    luasrc_LoadWeapons( baseLoadPath );
	    luasrc_LoadEntities( baseLoadPath );
	    luasrc_LoadEffects( baseLoadPath );
	  }

	  char loadPath[MAX_PATH];
	  Q_snprintf( loadPath, sizeof( loadPath ), "gamemodes/%s/content/", gamemode );
	  luasrc_LoadWeapons( loadPath );
	  luasrc_LoadEntities( loadPath );
	  luasrc_LoadEffects( loadPath );

	  char canonicalPath[MAX_PATH];
	  Q_snprintf( canonicalPath, sizeof( canonicalPath ), "gamemodes/%s/entities/", LUA_BASE_GAMEMODE );
	  luasrc_LoadWeapons( canonicalPath );
	  luasrc_LoadEntities( canonicalPath );
	  luasrc_LoadEffects( canonicalPath );
	  if ( Q_stricmp( gamemode, LUA_BASE_GAMEMODE ) != 0 )
	  {
	    Q_snprintf( canonicalPath, sizeof( canonicalPath ), "gamemodes/%s/entities/", gamemode );
	    luasrc_LoadWeapons( canonicalPath );
	    luasrc_LoadEntities( canonicalPath );
	    luasrc_LoadEffects( canonicalPath );
	  }

	  // HL2SB: the baseclass registry is built at the END of the loader sequence
	  // (after weapons/entities/effects), exactly like the reference -- its own
	  // OnLoaded() comment says "once all the scripts are loaded we can set up
	  // the baseclass ... because load order could cause some entities to load
	  // before their bases".  Calling it here would see the classes that
	  // lua/autorun registered but not yet the lua/entities ones, which reported
	  // stock classes such as widget_bonemanip_* as deriving from a missing base.

	  BEGIN_LUA_CALL_HOOK("Initialize");
	  END_LUA_CALL_HOOK(0,0);

	  // HL2SB: the gamemode Lua has now registered its ammo types
	  // (gamemodes/<name>/gamemode/ammo.lua, pulled in by shared.lua),
	  // so push them into the engine every map load.
	  luasrc_ApplyAmmoTypes( GetAmmoDef() );

	  return true;
	}
	else
	{
	  lua_pop(L, 2);
	  Warning( "ERROR: Failed to set gamemode!\n" );
	  return false;
	}
  }
  else
  {
    lua_pop(L, 1);
	Warning( "ERROR: Failed to load gamemode module!\n" );
	return false;
  }
}

#ifdef LUA_SDK
#ifdef CLIENT_DLL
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
	luasrc_SetGamemode( pszCurrent );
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
	int current = 0;

#ifdef CLIENT_DLL
	const char *cmdname = "lua_dofile_cl";
#else
	const char *cmdname = "lua_dofile";
#endif
	char *substring = NULL;
	int substringLen = 0;
	if ( Q_strstr( partial, cmdname ) && strlen(partial) > strlen(cmdname) + 1 )
	{
		substring = (char *)partial + strlen( cmdname ) + 1;
		substringLen = strlen(substring);
	}
	
	FileFindHandle_t fh;

	char WildCard[ MAX_PATH ] = { 0 };
	if ( substring == NULL )
		substring = "";
	Q_snprintf( WildCard, sizeof( WildCard ), LUA_ROOT "/%s*", substring );
	Q_FixSlashes( WildCard );
	char const *fn = g_pFullFileSystem->FindFirstEx( WildCard, "MOD", &fh );
	while ( fn && current < COMMAND_COMPLETION_MAXITEMS )
	{
		if ( fn[0] != '.' )
		{
			char filename[ MAX_PATH ] = { 0 };
			Q_snprintf( filename, sizeof( filename ), LUA_ROOT "/%s/%s", substring, fn );
			Q_FixSlashes( filename );
			if ( filesystem->FileExists( filename, "MOD" ) )
			{
				Q_snprintf( commands[ current ], sizeof( commands[ current ] ), "%s %s%s", cmdname, substring, fn );
				current++;
			}
		}

		fn = g_pFullFileSystem->FindNext( fh );
	}
	g_pFullFileSystem->FindClose( fh );

	return current;
}

// ---------------------------------------------------------------------------
// HL2SB: shared body for lua_dofile(_cl) / lua_openscript(_cl) /
// lua_refresh_file (2026-09-20).  GMod names the "run a script file" command
// lua_openscript(_cl) and also exposes lua_refresh_file (simulate a file
// change to exercise auto-refresh); all three have the same semantics, so the
// bodies are funnelled here instead of being pasted per command name.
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

	char fullpath[ 512 ] = { 0 };
	char filename[ 256 ] = { 0 };
	Q_snprintf( filename, sizeof( filename ), LUA_ROOT "/%s", args.ArgS() );
	Q_strlower( filename );
	Q_FixSlashes( filename );
	if ( filesystem->FileExists( filename, "MOD" ) )
	{
		filesystem->RelativePathToFullPath( filename, "MOD", fullpath, sizeof( fullpath ) );
	}
	else
	{
		// filename is local to game dir for Steam, so we need to prepend game dir for regular file load
#ifdef CLIENT_DLL
		Q_snprintf( fullpath, sizeof( fullpath ), "%s/" LUA_ROOT "/%s", engine->GetGameDirectory(), args.ArgS() );
#else
		char gamePath[256];
		engine->GetGameDir( gamePath, 256 );
		Q_StripTrailingSlash( gamePath );
		Q_snprintf( fullpath, sizeof( fullpath ), "%s/" LUA_ROOT "/%s", gamePath, args.ArgS() );
#endif
		Q_strlower( fullpath );
		Q_FixSlashes( fullpath );
	}

	if ( Q_strstr( fullpath, ".." ) )
	{
		return;
	}
	Msg( "Running file %s...\n", args.ArgS() );
	luasrc_dofile( L, fullpath );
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

	// HL2SB (sbrust): GMod 的 lua_autorefresh_file -- 与 lua_refresh_file 同语义
	// 的 GMod 原名（lua_shared.dll 字符串簇里的两个 refresh 命令之一）。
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
//   sv_allowcslua   (above) - replicated, default 0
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

//-----------------------------------------------------------------------------
// HL2SB: the Lua side owns the ammo type definitions.
//
// The engine registers its built-in HL2MP ammo types first, then calls this
// once (from GetAmmoDef) so lua/game/shared/hl2sb_ammo.lua can override any
// field of those types, or add brand new ones.
//
// Only the fields a Lua entry actually supplies are touched; everything else
// keeps the value the engine registered.
//-----------------------------------------------------------------------------
static bool luasrc_AmmoFieldInt (lua_State *L, const char *pszKey, int &iOut)
{
  bool bFound = false;

  lua_getfield(L, -1, pszKey);

  if (lua_isnumber(L, -1))
  {
    iOut = luaL_checkint(L, -1);
    bFound = true;
  }

  lua_pop(L, 1);

  return bFound;
}

static bool luasrc_AmmoFieldFloat (lua_State *L, const char *pszKey, float &flOut)
{
  bool bFound = false;

  lua_getfield(L, -1, pszKey);

  if (lua_isnumber(L, -1))
  {
    flOut = (float)luaL_checknumber(L, -1);
    bFound = true;
  }

  lua_pop(L, 1);

  return bFound;
}

void luasrc_ApplyAmmoTypes (CAmmoDef *pAmmoDef)
{
  if (!pAmmoDef || !L || !g_bLuaInitialized)
    return;

  // GetAmmoDef is process-scoped, while these registrations belong to a map's
  // Lua state. Preserve the native entries, including any builtin overrides.
  if (!s_pLuaAmmoDef)
  {
    s_pLuaAmmoDef = pAmmoDef;
    s_LuaAmmoBaseline.AddMultipleToTail( pAmmoDef->m_nAmmoIndex, pAmmoDef->m_AmmoType );
  }

  lua_getglobal(L, "ammo");

  if (!lua_istable(L, -1))
  {
    lua_pop(L, 1);
    return;
  }

  lua_getfield(L, -1, "getammotypes");
  lua_remove(L, -2);  /* drop the ammo table, keep the function */

  if (!lua_isfunction(L, -1))
  {
    lua_pop(L, 1);
    return;
  }

  if (luasrc_pcall(L, 0, 1, 0) != 0)
  {
    /* luasrc_pcall leaves the error object on the stack; the sibling early-outs
    ** around this one pop theirs and this one used to leak a slot.  These run
    ** from weapon/map setup, so the slots used to add up -- and a leaked Lua
    ** stack is what AGENTS.md 5.4.2 turns into "HUD disappears" later. */
    lua_pop(L, 1);
    return;
  }

  if (!lua_istable(L, -1))
  {
    lua_pop(L, 1);
    return;
  }

  int iCount = (int)lua_objlen(L, -1);
  int iApplied = 0;

  for (int i = 1; i <= iCount; ++i)
  {
    lua_rawgeti(L, -1, i);

    if (lua_istable(L, -1))
    {
      lua_getfield(L, -1, "name");
      const char *pszName = lua_isstring(L, -1) ? lua_tostring(L, -1) : NULL;
      lua_pop(L, 1);

      if (pszName && pszName[0])
      {
        int iIndex = pAmmoDef->Index(pszName);

        if (iIndex <= 0)
        {
          /* A type the engine does not know about - create it. */
          int iDmgType = DMG_BULLET, iTracer = TRACER_NONE;
          int iPlrDmg = 0, iNpcDmg = 0, iCarry = 0, iFlags = 0;
          int iMinSplash = 4, iMaxSplash = 8;
          float flForce = 0.0f;

          luasrc_AmmoFieldInt(L, "dmgtype",   iDmgType);
          luasrc_AmmoFieldInt(L, "tracer",    iTracer);
          luasrc_AmmoFieldInt(L, "plydmg",    iPlrDmg);
          luasrc_AmmoFieldInt(L, "npcdmg",    iNpcDmg);
          luasrc_AmmoFieldInt(L, "maxcarry",  iCarry);
          luasrc_AmmoFieldFloat(L, "force",   flForce);
          luasrc_AmmoFieldInt(L, "flags",     iFlags);
          luasrc_AmmoFieldInt(L, "minsplash", iMinSplash);
          luasrc_AmmoFieldInt(L, "maxsplash", iMaxSplash);

          pAmmoDef->AddAmmoType( pszName, iDmgType, iTracer, iPlrDmg, iNpcDmg,
                                 iCarry, flForce, iFlags, iMinSplash, iMaxSplash );

          iIndex = pAmmoDef->Index(pszName);

          if (iIndex > 0)
          {
            Msg( "[Ammo] Lua added ammo type '%s'\n", pszName );
            ++iApplied;
          }
          else
          {
            Warning( "[Ammo] Lua could not add ammo type '%s' (ammo table full?)\n", pszName );
          }
        }
        else
        {
          Ammo_t *pAmmo = &pAmmoDef->m_AmmoType[iIndex];
          int iValue = 0;
          float flValue = 0.0f;

          if (luasrc_AmmoFieldInt(L, "dmgtype", iValue))
            pAmmo->nDamageType = iValue;

          if (luasrc_AmmoFieldInt(L, "tracer", iValue))
            pAmmo->eTracerType = iValue;

          /* Clearing the cvar pointer makes the integer value win. */
          if (luasrc_AmmoFieldInt(L, "plydmg", iValue))
          {
            pAmmo->pPlrDmg = iValue;
            pAmmo->pPlrDmgCVar = NULL;
          }

          if (luasrc_AmmoFieldInt(L, "npcdmg", iValue))
          {
            pAmmo->pNPCDmg = iValue;
            pAmmo->pNPCDmgCVar = NULL;
          }

          if (luasrc_AmmoFieldInt(L, "maxcarry", iValue))
          {
            pAmmo->pMaxCarry = iValue;
            pAmmo->pMaxCarryCVar = NULL;
          }

          if (luasrc_AmmoFieldFloat(L, "force", flValue))
            pAmmo->physicsForceImpulse = flValue;

          if (luasrc_AmmoFieldInt(L, "flags", iValue))
            pAmmo->nFlags = iValue;

          if (luasrc_AmmoFieldInt(L, "minsplash", iValue))
            pAmmo->nMinSplashSize = iValue;

          if (luasrc_AmmoFieldInt(L, "maxsplash", iValue))
            pAmmo->nMaxSplashSize = iValue;

          ++iApplied;
        }
      }
    }

    lua_pop(L, 1);  /* pop the ammo entry */
  }

  lua_pop(L, 1);    /* pop the table */

  if (iApplied > 0)
    Msg( "[Ammo] applied %d Lua ammo definition(s)\n", iApplied );

  //--------------------------------------------------------------------------
  // HL2SB: also consume game.AddAmmoType() entries.
  //
  // GMod addons call game.AddAmmoType({ name = "rb655_nyan" }) at file scope.
  // That lands in extensions/game.lua's local AmmoTypes table, retrieved by
  // game.BuildAmmoTypes().  The ammo-module path above never sees it, so the
  // weapon logs "using undefined primary ammo type (rb655_nyan)" every load.
  // Same field names as the ammo module (name / dmgtype / tracer / ...).
  //--------------------------------------------------------------------------
  lua_getglobal(L, "game");
  if (!lua_istable(L, -1))
  {
    lua_pop(L, 1);
    return;
  }

  lua_getfield(L, -1, "BuildAmmoTypes");
  lua_remove(L, -2);  /* drop game table */

  if (!lua_isfunction(L, -1))
  {
    lua_pop(L, 1);
    return;
  }

  if (luasrc_pcall(L, 0, 1, 0) != 0)
  {
    /* luasrc_pcall leaves the error object on the stack; the sibling early-outs
    ** around this one pop theirs and this one used to leak a slot.  These run
    ** from weapon/map setup, so the slots used to add up -- and a leaked Lua
    ** stack is what AGENTS.md 5.4.2 turns into "HUD disappears" later. */
    lua_pop(L, 1);
    return;
  }

  if (!lua_istable(L, -1))
  {
    lua_pop(L, 1);
    return;
  }

  int iGameCount = (int)lua_objlen(L, -1);
  int iGameApplied = 0;

  for (int i = 1; i <= iGameCount; ++i)
  {
    lua_rawgeti(L, -1, i);

    if (lua_istable(L, -1))
    {
      lua_getfield(L, -1, "name");
      const char *pszName = lua_isstring(L, -1) ? lua_tostring(L, -1) : NULL;
      lua_pop(L, 1);

      if (pszName && pszName[0] && pAmmoDef->Index(pszName) <= 0)
      {
        int iDmgType = DMG_BULLET, iTracer = TRACER_NONE;
        int iPlrDmg = 0, iNpcDmg = 0, iCarry = 9999, iFlags = 0;
        int iMinSplash = 4, iMaxSplash = 8;
        float flForce = 0.0f;

        luasrc_AmmoFieldInt(L, "dmgtype",   iDmgType);
        luasrc_AmmoFieldInt(L, "tracer",    iTracer);
        luasrc_AmmoFieldInt(L, "plydmg",    iPlrDmg);
        luasrc_AmmoFieldInt(L, "npcdmg",    iNpcDmg);
        luasrc_AmmoFieldInt(L, "maxcarry",  iCarry);
        luasrc_AmmoFieldFloat(L, "force",   flForce);
        luasrc_AmmoFieldInt(L, "flags",     iFlags);
        luasrc_AmmoFieldInt(L, "minsplash", iMinSplash);
        luasrc_AmmoFieldInt(L, "maxsplash", iMaxSplash);

        pAmmoDef->AddAmmoType( pszName, iDmgType, iTracer, iPlrDmg, iNpcDmg,
                               iCarry, flForce, iFlags, iMinSplash, iMaxSplash );

        if (pAmmoDef->Index(pszName) > 0)
        {
          Msg( "[Ammo] game.AddAmmoType added '%s'\n", pszName );
          ++iGameApplied;
        }
      }
    }

    lua_pop(L, 1);  /* pop the ammo entry */
  }

  lua_pop(L, 1);    /* pop BuildAmmoTypes result */

  if (iGameApplied > 0)
    Msg( "[Ammo] applied %d game.AddAmmoType definition(s)\n", iGameApplied );
}
