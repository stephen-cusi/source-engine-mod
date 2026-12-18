//===== Copyright © 1996-2005, Valve Corporation, All rights reserved. ======//
//
// Purpose: Interfaces between the client.dll and engine
//
//===========================================================================//

#define lcdll_int_cpp

#include "cbase.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "mathlib/lvector.h"
#include "filesystem.h"
#include "inetchannelinfo.h"
#include "hl2sb_gma.h"
#include "KeyValues.h"
#include "tier0/icommandline.h"
#include "tier1/utlbuffer.h"
#include "tier1/checksum_md5.h"
#include <string>
#include <vector>

// Register mode settings before the menu Lua state reads its ConVars.
// Reference behavior scans all installed modes and leaves existing commands
// and variables untouched.
void HL2SB_RegisterMenuGamemodeSettings()
{
  FileFindHandle_t handle = FILESYSTEM_INVALID_FIND_HANDLE;
  const char *mode = filesystem->FindFirstEx( "gamemodes/*", "GAME", &handle );
  while ( mode ) {
    if ( mode[0] != '.' && filesystem->FindIsDirectory( handle ) ) {
      char path[MAX_PATH];
      const int length = Q_snprintf( path, sizeof( path ), "gamemodes/%s/%s.txt", mode, mode );
      if ( length >= 0 && length < (int)sizeof( path ) ) {
        KeyValues *definition = new KeyValues( "Gamemode" );
        if ( definition->LoadFromFile( filesystem, path, "GAME" ) ) {
          KeyValues *settings = definition->FindKey( "settings" );
          if ( settings ) FOR_EACH_SUBKEY( settings, setting ) {
            if ( setting->GetInt( "dontcreate", 0 ) ) continue;
            const char *name = setting->GetString( "name", "" );
            bool valid = Q_strlen( name ) >= 2;
            for ( const unsigned char *p = reinterpret_cast<const unsigned char *>( name ); valid && *p; ++p ) {
              const unsigned char c = *p;
              valid = ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) ||
                      ( c >= '0' && c <= '9' ) || c == '!' || c == '+' || c == '-' ||
                      c == '.' || c == '^' || c == '_' || c == '~';
            }
            if ( !valid || g_pCVar->FindCommandBase( name ) ) continue;
            int flags = FCVAR_ARCHIVE | FCVAR_NOTIFY | ( 1 << 27 );
            if ( setting->GetInt( "replicate", 1 ) ) flags |= FCVAR_REPLICATED;
            new ConVar( V_strdup( name ), V_strdup( setting->GetString( "default", "" ) ),
                        flags, V_strdup( setting->GetString( "help", "" ) ) );
          }
        }
        definition->deleteThis();
      }
    }
    mode = filesystem->FindNext( handle );
  }
  if ( handle != FILESYSTEM_INVALID_FIND_HANDLE ) filesystem->FindClose( handle );
}

static int engine_GetDemoPlaybackTimeScale (lua_State *L) {
  lua_pushnumber( L, engine->GetDemoPlaybackTimeScale() );
  return 1;
}

static int engine_GetDemoPlaybackTick (lua_State *L) {
  lua_pushnumber( L, engine->GetDemoPlaybackTick() );
  return 1;
}

static int engine_GetDemoPlaybackStartTick (lua_State *L) {
  lua_pushnumber( L, engine->GetDemoPlaybackStartTick() );
  return 1;
}

static int engine_GetDemoPlaybackTotalTicks (lua_State *L) {
  lua_pushnumber( L, engine->GetDemoPlaybackTotalTicks() );
  return 1;
}

static int engine_AbsoluteFrameTime (lua_State *L) {
  lua_pushnumber( L, gpGlobals->absoluteframetime );
  return 1;
}

static int engine_ServerFrameTime (lua_State *L) {
  float flFrameTime = 0.0f;
  float flStandardDeviation = 0.0f;
  if ( const INetChannelInfo *pChannel = engine->GetNetChannelInfo() )
    pChannel->GetRemoteFramerate( &flFrameTime, &flStandardDeviation );
  lua_pushnumber( L, flFrameTime );
  lua_pushnumber( L, flStandardDeviation );
  return 2;
}

static int engine_CurrentServerAddress (lua_State *L) {
  const INetChannelInfo *pChannel = engine->GetNetChannelInfo();
  const char *pszAddress = pChannel ? pChannel->GetAddress() : NULL;
  if ( !pszAddress )
    return 0;
  lua_pushstring( L, pszAddress );
  return 1;
}

static int engine_ActiveGamemode (lua_State *L) {
  ConVarRef mode( "gamemode" );
  lua_pushstring( L, mode.IsValid() ? mode.GetString() : "sandbox" );
  return 1;
}

extern int OPGM_EngineGetGamemodes( lua_State *L );

static int engine_GetUserContent (lua_State *L) {
  lua_newtable( L );
  return 1;
}

static int menu_GetAddonStatus (lua_State *L) {
  lua_pushboolean( L, CommandLine()->FindParm( "-noaddons" ) != 0 );
  lua_pushboolean( L, CommandLine()->FindParm( "-noworkshop" ) != 0 );
  return 2;
}

#include <map>

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

static int engine_WriteSave (lua_State *L) {
  size_t length = 0;
  const char *payload = luaL_checklstring( L, 1, &length );
  const char *name = luaL_checkstring( L, 2 );
  if ( length < 3 || length > 0x7fffffff || !name[0] ||
       Q_strstr( name, ".." ) || Q_strstr( name, "/" ) || Q_strstr( name, "\\" ) ||
       Q_strstr( name, ":" ) )
    return 0;

  char map[MAX_PATH];
  Q_FileBase( engine->GetLevelName(), map, sizeof( map ) );
  if ( !map[0] ) return 0;

  char path[MAX_PATH];
  Q_snprintf( path, sizeof( path ), "saves/%s.gms", name );
  filesystem->CreateDirHierarchy( "saves", "MOD" );
  if ( filesystem->FileExists( path, "MOD" ) ) return 0;

  CUtlBuffer data( 0, 0, 0 );
  data.Put( "GMS3", 4 );
  data.PutString( map );
  data.PutString( "WSID:" );
  data.Put( payload, (int)length );
  if ( !filesystem->WriteFile( path, "MOD", data ) )
    Warning( "Unable to write save %s\n", path );
  else {
    char preview[MAX_PATH];
    Q_snprintf( preview, sizeof(preview), "saves/%s.jpg", name );
    extern void HL2SB_QueueSavePreview( const char *path );
    HL2SB_QueueSavePreview( preview );
  }
  return 0;
}

// Reference behavior rejects empty paths, leading slashes, and reserved/traversal
// substrings before opening a dupe file from disk.
static bool HL2SB_IsValidRelativeDupePath( const char *path ) {
  if ( !path || !path[0] || path[0] == '/' || path[0] == '\\' )
    return false;

  static const char *const kRejected[] = {
    "\\\\", ":", "..", "\n", "\r", "\t", "?", "|", ">", "<", "\""
  };
  for ( size_t i = 0; i < ARRAYSIZE( kRejected ); ++i ) {
    if ( Q_strstr( path, kRejected[i] ) )
      return false;
  }
  return true;
}

// Reference behavior reads raw byte strings with lua_tolstring (missing or
// non-string arguments silently act as empty without raising a Lua error),
// names the files after the raw payload MD5 under dupes/, refuses to
// overwrite existing dupes, and writes the 4-byte "DUP3" header plus payload.
static int engine_WriteDupe (lua_State *L) {
  size_t dataLen = 0;
  const char *data = lua_tolstring( L, 1, &dataLen );
  size_t jpegLen = 0;
  const char *jpeg = lua_tolstring( L, 2, &jpegLen );
  if ( !filesystem || dataLen > 0x7fffffff || jpegLen > 0x7fffffff )
    return 0;

  MD5Context_t ctx;
  MD5Init( &ctx );
  if ( data && dataLen > 0 )
    MD5Update( &ctx, reinterpret_cast<const unsigned char *>( data ), static_cast<unsigned int>( dataLen ) );
  unsigned char digest[MD5_DIGEST_LENGTH];
  MD5Final( digest, &ctx );

  char hex[MD5_DIGEST_LENGTH * 2 + 1];
  for ( int i = 0; i < MD5_DIGEST_LENGTH; ++i )
    Q_snprintf( hex + i * 2, 3, "%02x", digest[i] );
  hex[MD5_DIGEST_LENGTH * 2] = '\0';

  filesystem->CreateDirHierarchy( "dupes", "MOD" );

  char dupePath[MAX_PATH];
  Q_snprintf( dupePath, sizeof( dupePath ), "dupes/%s.dupe", hex );
  if ( filesystem->FileExists( dupePath, "MOD" ) )
    return 0;

  CUtlBuffer dupeBuf( 0, 0, 0 );
  dupeBuf.Put( "DUP3", 4 );
  if ( data && dataLen > 0 )
    dupeBuf.Put( data, static_cast<int>( dataLen ) );
  filesystem->WriteFile( dupePath, "MOD", dupeBuf );

  char jpgPath[MAX_PATH];
  Q_snprintf( jpgPath, sizeof( jpgPath ), "dupes/%s.jpg", hex );
  CUtlBuffer jpgBuf( 0, 0, 0 );
  jpgBuf.EnsureCapacity( 1 );
  if ( jpeg && jpegLen > 0 )
    jpgBuf.Put( jpeg, static_cast<int>( jpegLen ) );
  filesystem->WriteFile( jpgPath, "MOD", jpgBuf );

  lua_pushboolean( L, 1 );
  return 1;
}

static int engine_OpenDupe (lua_State *L) {
  const char *path = luaL_checkstring( L, 1 );
  if ( !filesystem || !HL2SB_IsValidRelativeDupePath( path ) )
    return 0;

  CUtlBuffer buf( 0, 0, 0 );
  if ( !filesystem->ReadFile( path, "MOD", buf ) )
    return 0;

  const int totalSize = buf.TellMaxPut();
  if ( totalSize < 4 )
    return 0;

  const unsigned char *bytes = static_cast<const unsigned char *>( buf.Base() );
  if ( !bytes || bytes[0] != 'D' || bytes[1] != 'U' || bytes[2] != 'P' )
    return 0;

  int headerSize = 0;
  if ( bytes[3] == '1' )
    headerSize = 16;
  else if ( bytes[3] == '3' )
    headerSize = 4;
  else
    return 0;

  const int remaining = totalSize - headerSize;
  if ( remaining < 1 || remaining > 2097152 ) {
    Warning( "Dupe Filesize is crazy (%i)\n", remaining );
    return 0;
  }

  lua_newtable( L );
  lua_pushlstring( L, reinterpret_cast<const char *>( bytes + headerSize ), static_cast<size_t>( remaining ) );
  lua_setfield( L, -2, "data" );
  return 1;
}



static int engine_ActivateOccluder (lua_State *L) {
  engine->ActivateOccluder(luaL_checkint(L, 1), luaL_checkboolean(L, 2));
  return 0;
}

static int engine_ChangeTeam (lua_State *L) {
  engine->ChangeTeam(luaL_checkstring(L, 1));
  return 0;
}

static int engine_CheckDoneKeyTrapping (lua_State *L) {
  ButtonCode_t code = (ButtonCode_t)luaL_checkint(L, 1);
  lua_pushboolean(L, engine->CheckDoneKeyTrapping(code));
  return 1;
}

static int engine_CheckPoint (lua_State *L) {
  engine->CheckPoint(luaL_checkstring(L, 1));
  return 0;
}

static int engine_ClientCmd (lua_State *L) {
  engine->ClientCmd(luaL_checkstring(L, 1));
  return 0;
}

static int engine_ClientCmd_Unrestricted (lua_State *L) {
  engine->ClientCmd_Unrestricted(luaL_checkstring(L, 1));
  return 0;
}

static int engine_Con_IsVisible (lua_State *L) {
  lua_pushboolean(L, engine->Con_IsVisible());
  return 1;
}

static int engine_CopyFrameBufferToMaterial (lua_State *L) {
  lua_pushboolean(L, engine->CopyFrameBufferToMaterial(luaL_checkstring(L, 1)));
  return 1;
}

static int engine_CullBox (lua_State *L) {
  lua_pushboolean(L, engine->CullBox(luaL_checkvector(L, 1), luaL_checkvector(L, 2)));
  return 1;
}

static int engine_DoesBoxTouchAreaFrustum (lua_State *L) {
  lua_pushboolean(L, engine->DoesBoxTouchAreaFrustum(luaL_checkvector(L, 1), luaL_checkvector(L, 2), luaL_checkint(L, 3)));
  return 1;
}

static int engine_DrawPortals (lua_State *L) {
  engine->DrawPortals();
  return 0;
}

static int engine_EngineStats_BeginFrame (lua_State *L) {
  engine->EngineStats_BeginFrame();
  return 0;
}

static int engine_EngineStats_EndFrame (lua_State *L) {
  engine->EngineStats_EndFrame();
  return 0;
}

static int engine_ExecuteClientCmd (lua_State *L) {
  engine->ExecuteClientCmd(luaL_checkstring(L, 1));
  return 0;
}

static int engine_FireEvents (lua_State *L) {
  engine->FireEvents();
  return 0;
}

static int engine_GameLumpSize (lua_State *L) {
  engine->GameLumpSize(luaL_checkint(L, 1));
  return 1;
}

static int engine_GameLumpVersion (lua_State *L) {
  engine->GameLumpVersion(luaL_checkint(L, 1));
  return 1;
}

static int engine_GetAppID (lua_State *L) {
  lua_pushinteger(L, engine->GetAppID());
  return 1;
}

static int engine_GetDXSupportLevel (lua_State *L) {
  lua_pushinteger(L, engine->GetDXSupportLevel());
  return 1;
}

// Enumerate mounted local addon content for the original content browser.
extern bool HL2SB_IsGarrysModGameDirectory();

static int engine_GetAddons (lua_State *L) {
  struct Addon { std::string title, path; int models; };
  static std::string previousPaths;
  static std::vector<Addon> addons;
  char paths[32768]; filesystem->GetSearchPath("GAME", true, paths, sizeof(paths));
  if (previousPaths != paths) {
    previousPaths = paths; addons.clear();
    const char *position = paths;
    while (*position) {
      const char *end = strchr(position, ';'); if (!end) end = position + strlen(position);
      std::string path(position, end - position);
      for (size_t i = 0; i < path.size(); ++i) if (path[i] == '\\') path[i] = '/';
      while (!path.empty() && path[path.size() - 1] == '/') path.resize(path.size() - 1);
      const char *marker = Q_stristr(path.c_str(), "/addons/");
      if (marker && filesystem->IsDirectory(path.c_str())) {
        std::string title = path.substr(path.find_last_of('/') + 1);
        bool duplicate = false;
        for (size_t i = 0; i < addons.size(); ++i) if (addons[i].path == path) duplicate = true;
        if (!duplicate) {
          filesystem->AddSearchPath(path.c_str(), title.c_str(), PATH_ADD_TO_TAIL);
          Addon entry = { title, path, 0 };
          std::vector<std::string> directories; directories.push_back("models");
          for (size_t i = 0; i < directories.size(); ++i) {
            FileFindHandle_t handle;
            std::string pattern = directories[i] + "/*";
            const char *file = filesystem->FindFirstEx(pattern.c_str(), title.c_str(), &handle);
            while (file) {
              if (file[0] != '.') {
                if (filesystem->FindIsDirectory(handle)) directories.push_back(directories[i] + "/" + file);
                else {
                  const char *extension = V_GetFileExtension(file);
                  if (extension && !Q_stricmp(extension, "mdl")) ++entry.models;
                }
              }
              file = filesystem->FindNext(handle);
            }
            filesystem->FindClose(handle);
          }
          addons.push_back(entry);
        }
      }
      position = *end ? end + 1 : end;
    }
  }
  lua_newtable(L);
  for (size_t i = 0; i < addons.size(); ++i) {
    lua_newtable(L);
    lua_pushstring(L, addons[i].title.c_str()); lua_setfield(L, -2, "title");
    std::string file = "addons/" + addons[i].title;
    lua_pushstring(L, file.c_str()); lua_setfield(L, -2, "file");
    lua_pushstring(L, ""); lua_setfield(L, -2, "tags");
    lua_pushstring(L, "0"); lua_setfield(L, -2, "wsid");
    lua_pushboolean(L, true); lua_setfield(L, -2, "mounted");
    lua_pushboolean(L, true); lua_setfield(L, -2, "downloaded");
    lua_pushinteger(L, addons[i].models); lua_setfield(L, -2, "models");
    lua_pushinteger(L, 0); lua_setfield(L, -2, "timeadded");
    lua_pushinteger(L, 0); lua_setfield(L, -2, "updated");
    lua_pushinteger(L, 0); lua_setfield(L, -2, "size");
    lua_rawseti(L, -2, i + 1);
  }
  HL2SB_AppendMountedWorkshopAddons( L, addons.size() + 1 );

  if ( L == LGameUI && HL2SB_IsGarrysModGameDirectory() ) {
    int next = static_cast<int>( lua_objlen( L, -1 ) ) + 1;
    std::map<std::string, int> mountedIndices;
    for ( int i = static_cast<int>( addons.size() ) + 1; i < next; ++i ) {
      lua_rawgeti( L, -1, i );
      lua_getfield( L, -1, "wsid" );
      mountedIndices[lua_tostring( L, -1 )] = i;
      lua_pop( L, 2 );
    }
    HL2SB_PushLocalWorkshopContent( L, engine->GetGameDirectory(), true );
    const int count = static_cast<int>( lua_objlen( L, -1 ) );
    for ( int i = 1; i <= count; ++i ) {
      lua_rawgeti( L, -1, i );
      lua_getfield( L, -1, "wsid" );
      const auto mounted = mountedIndices.find( lua_tostring( L, -1 ) );
      lua_pop( L, 1 );
      lua_pushinteger( L, 0 );
      lua_setfield( L, -2, "models" );
      lua_rawseti( L, -3, mounted == mountedIndices.end() ? next++ : mounted->second );
    }
    lua_pop( L, 1 );
  }
  return 1;
}

extern int HL2SB_EngineGetGames( lua_State *L );
extern int HL2SB_EngineGetContentSources( lua_State *L );
extern int HL2SB_EngineMountContentSource( lua_State *L );
extern int HL2SB_EngineSetContentMounted( lua_State *L );
extern int HL2SB_EngineSetMounted( lua_State *L );

static int engine_GetLocalWorkshopContent (lua_State *L) {
  HL2SB_PushLocalWorkshopContent( L, engine ? engine->GetGameDirectory() : NULL );
  return 1;
}

static int engine_GetEngineBuildNumber (lua_State *L) {
  lua_pushinteger(L, engine->GetEngineBuildNumber());
  return 1;
}

static int engine_GetGameDirectory (lua_State *L) {
  lua_pushstring(L, engine->GetGameDirectory());
  return 1;
}

static int engine_GetLastTimeStamp (lua_State *L) {
  lua_pushnumber(L, engine->GetLastTimeStamp());
  return 1;
}

// HL2SB (2026-09-21): engine.TickInterval() -- GMod's per-server-tick seconds.
// The gmod_compat shim wanted to map it to "Engines.GetIntervalPerTick", but
// that library does not exist in this fork, so the field was nil; scp173's
// settings coroutine called it on line 49 right AFTER re-registering every
// entity's render group, so every frame every entity pushed a net message to
// the server and then died -- the think-rate flood that made the statue unable
// to move.
static int engine_TickInterval (lua_State *L) {
  lua_pushnumber(L, gpGlobals->interval_per_tick);
  return 1;
}

static int engine_GetLevelName (lua_State *L) {
  lua_pushstring(L, engine->GetLevelName());
  return 1;
}

static int engine_GetLightForPoint (lua_State *L) {
  Vector v = engine->GetLightForPoint(luaL_checkvector(L, 1), luaL_checkboolean(L, 2));
  lua_pushvector(L, v);
  return 1;
}

static int engine_GetLightForPointFast (lua_State *L) {
  Vector v = engine->GetLightForPointFast(luaL_checkvector(L, 1), luaL_checkboolean(L, 2));
  lua_pushvector(L, v);
  return 1;
}

static int engine_GetLocalPlayer (lua_State *L) {
  lua_pushinteger(L, engine->GetLocalPlayer());
  return 1;
}

static int engine_GetMainMenuBackgroundName (lua_State *L) {
  char * dest = "";
  engine->GetMainMenuBackgroundName(dest, luaL_checkint(L, 2));
  lua_pushstring(L, dest);
  return 1;
}

static int engine_GetMapEntitiesString (lua_State *L) {
  lua_pushstring(L, engine->GetMapEntitiesString());
  return 1;
}

static int engine_GetMaxClients (lua_State *L) {
  lua_pushinteger(L, engine->GetMaxClients());
  return 1;
}

static int engine_GetMostRecentSaveGame (lua_State *L) {
  lua_pushstring(L, engine->GetMostRecentSaveGame());
  return 1;
}

static int engine_GetPlayerForUserID (lua_State *L) {
  lua_pushinteger(L, engine->GetPlayerForUserID(luaL_checkint(L, 1)));
  return 1;
}

static int engine_GetPlayerInfo (lua_State *L) {
  player_info_t pinfo;
  lua_pushboolean(L, engine->GetPlayerInfo(luaL_checkint(L, 1), &pinfo));
  lua_newtable(L);
  lua_pushstring(L, "name");
  lua_pushstring(L, pinfo.name);
  lua_settable(L, -3);
  lua_pushstring(L, "userID");
  lua_pushinteger(L, pinfo.userID);
  lua_settable(L, -3);
  lua_pushstring(L, "guid");
  lua_pushstring(L, pinfo.guid);
  lua_settable(L, -3);
  lua_pushstring(L, "friendsID");
  lua_pushinteger(L, pinfo.friendsID);
  lua_settable(L, -3);
  lua_pushstring(L, "friendsName");
  lua_pushstring(L, pinfo.friendsName);
  lua_settable(L, -3);
  lua_pushstring(L, "fakeplayer");
  lua_pushboolean(L, pinfo.fakeplayer);
  lua_settable(L, -3);
  lua_pushstring(L, "ishltv");
  lua_pushboolean(L, pinfo.ishltv);
  lua_settable(L, -3);
  return 2;
}

static int engine_GetProductVersionString (lua_State *L) {
  lua_pushstring(L, engine->GetProductVersionString());
  return 1;
}

static int engine_GetScreenAspectRatio (lua_State *L) {
  lua_pushnumber(L, engine->GetScreenAspectRatio());
  return 1;
}

static int engine_GetScreenSize (lua_State *L) {
  int width, height;
  engine->GetScreenSize(width, height);
  lua_pushinteger(L, width);
  lua_pushinteger(L, height);
  return 2;
}

static int engine_GetUILanguage (lua_State *L) {
  char * dest = "";
  engine->GetUILanguage(dest, luaL_checkint(L, 1));
  lua_pushstring(L, dest);
  return 1;
}

static int engine_GrabPreColorCorrectedFrame (lua_State *L) {
  engine->GrabPreColorCorrectedFrame(luaL_checkint(L, 1), luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4));
  return 0;
}

static int engine_IsBoxInViewCluster (lua_State *L) {
  luaL_checkint(L, engine->IsBoxInViewCluster(luaL_checkvector(L, 1), luaL_checkvector(L, 2)));
  return 1;
}

static int engine_IsBoxVisible (lua_State *L) {
  luaL_checkint(L, engine->IsBoxVisible(luaL_checkvector(L, 1), luaL_checkvector(L, 2)));
  return 1;
}

static int engine_IsConnected (lua_State *L) {
  lua_pushboolean(L, engine->IsConnected());
  return 1;
}

static int engine_IsDrawingLoadingImage (lua_State *L) {
  lua_pushboolean(L, engine->IsDrawingLoadingImage());
  return 1;
}

static int engine_IsHammerRunning (lua_State *L) {
  lua_pushboolean(L, engine->IsHammerRunning());
  return 1;
}

static int engine_IsHLTV (lua_State *L) {
  lua_pushboolean(L, engine->IsHLTV());
  return 1;
}

static int engine_IsInEditMode (lua_State *L) {
  lua_pushboolean(L, engine->IsInEditMode());
  return 1;
}

static int engine_IsInGame (lua_State *L) {
  lua_pushboolean(L, engine->IsInGame());
  return 1;
}

static int engine_IsLevelMainMenuBackground (lua_State *L) {
  lua_pushboolean(L, engine->IsLevelMainMenuBackground());
  return 1;
}

static int engine_IsLowViolence (lua_State *L) {
  lua_pushboolean(L, engine->IsLowViolence());
  return 1;
}

static int engine_IsOccluded (lua_State *L) {
  luaL_checkboolean(L, engine->IsOccluded(luaL_checkvector(L, 1), luaL_checkvector(L, 2)));
  return 1;
}

static int engine_IsPaused (lua_State *L) {
  lua_pushboolean(L, engine->IsPaused());
  return 1;
}

static int engine_IsPlayingDemo (lua_State *L) {
  lua_pushboolean(L, engine->IsPlayingDemo());
  return 1;
}

static int engine_IsPlayingTimeDemo (lua_State *L) {
  lua_pushboolean(L, engine->IsPlayingTimeDemo());
  return 1;
}

static int engine_IsRecordingDemo (lua_State *L) {
  lua_pushboolean(L, engine->IsRecordingDemo());
  return 1;
}

static int engine_IsSaveInProgress (lua_State *L) {
  lua_pushboolean(L, engine->IsSaveInProgress());
  return 1;
}

static int engine_IsSkyboxVisibleFromPoint (lua_State *L) {
  lua_pushinteger(L, engine->IsSkyboxVisibleFromPoint(luaL_checkvector(L, 1)));
  return 1;
}

static int engine_IsTakingScreenshot (lua_State *L) {
  lua_pushboolean(L, engine->IsTakingScreenshot());
  return 1;
}

static int engine_Key_BindingForKey (lua_State *L) {
  ButtonCode_t code = (ButtonCode_t)luaL_checkint(L, 1);
  lua_pushstring(L, engine->Key_BindingForKey(code));
  return 1;
}

static int engine_Key_LookupBinding (lua_State *L) {
  lua_pushstring(L, engine->Key_LookupBinding(luaL_checkstring(L, 1)));
  return 1;
}

static int engine_LevelLeafCount (lua_State *L) {
  lua_pushinteger(L, engine->LevelLeafCount());
  return 1;
}

static int engine_LightStyleValue (lua_State *L) {
  lua_pushnumber(L, engine->LightStyleValue(luaL_checkint(L, 1)));
  return 1;
}

static int engine_LinearToGamma (lua_State *L) {
  float linear = luaL_checknumber(L, 1);
  float gamma;
  engine->LinearToGamma(&linear, &gamma);
  lua_pushnumber(L, gamma);
  return 1;
}

static int engine_MapHasHDRLighting (lua_State *L) {
  lua_pushboolean(L, engine->MapHasHDRLighting());
  return 1;
}

static int engine_MapLoadFailed (lua_State *L) {
  lua_pushboolean(L, engine->MapLoadFailed());
  return 1;
}

static int engine_OnStorageDeviceDetached (lua_State *L) {
  engine->OnStorageDeviceDetached();
  return 0;
}

static int engine_REMOVED_SteamProcessCall (lua_State *L) {
  bool finished = luaL_checkboolean(L, 1);
  lua_pushboolean(L, engine->REMOVED_SteamProcessCall(finished));
  return 1;
}

static int engine_ResetDemoInterpolation (lua_State *L) {
  engine->ResetDemoInterpolation();
  return 0;
}

static int engine_SentenceGroupIndexFromName (lua_State *L) {
  lua_pushinteger(L, engine->SentenceGroupIndexFromName(luaL_checkstring(L, 1)));
  return 1;
}

static int engine_SentenceGroupNameFromIndex (lua_State *L) {
  lua_pushstring(L, engine->SentenceGroupNameFromIndex(luaL_checkint(L, 1)));
  return 1;
}

static int engine_SentenceIndexFromName (lua_State *L) {
  lua_pushinteger(L, engine->SentenceIndexFromName(luaL_checkstring(L, 1)));
  return 1;
}

static int engine_SentenceLength (lua_State *L) {
  lua_pushnumber(L, engine->SentenceLength(luaL_checkint(L, 1)));
  return 1;
}

static int engine_SentenceNameFromIndex (lua_State *L) {
  lua_pushstring(L, engine->SentenceNameFromIndex(luaL_checkint(L, 1)));
  return 1;
}

static int engine_ServerCmd (lua_State *L) {
  engine->ServerCmd(luaL_checkstring(L, 1), luaL_checkboolean(L, 2));
  return 0;
}

static int engine_SetMapLoadFailed (lua_State *L) {
  engine->SetMapLoadFailed(luaL_checkboolean(L, 1));
  return 0;
}

static int engine_SetRestrictClientCommands (lua_State *L) {
  engine->SetRestrictClientCommands(luaL_checkboolean(L, 1));
  return 0;
}

static int engine_SetRestrictServerCommands (lua_State *L) {
  engine->SetRestrictServerCommands(luaL_checkboolean(L, 1));
  return 0;
}

static int engine_Sound_ExtraUpdate (lua_State *L) {
  engine->Sound_ExtraUpdate();
  return 0;
}

static int engine_StartKeyTrapMode (lua_State *L) {
  engine->StartKeyTrapMode();
  return 0;
}

static int engine_StartXboxExitingProcess (lua_State *L) {
  engine->StartXboxExitingProcess();
  return 0;
}

static int engine_SupportsHDR (lua_State *L) {
  lua_pushboolean(L, engine->SupportsHDR());
  return 1;
}

static int engine_Time (lua_State *L) {
  lua_pushnumber(L, engine->Time());
  return 1;
}


static int engine_TickCount( lua_State *L ) {
  lua_pushnumber( L, gpGlobals->tickcount );
  return 1;
}

static const luaL_Reg enginelib[] = {
  {"WriteSave", engine_WriteSave},
  {"TickCount", engine_TickCount},
  {"ActivateOccluder",   engine_ActivateOccluder},
  {"ChangeTeam",  engine_ChangeTeam},
  {"CheckDoneKeyTrapping",  engine_CheckDoneKeyTrapping},
  {"CheckPoint",  engine_CheckPoint},
  {"ClientCmd", engine_ClientCmd},
  {"ClientCmd_Unrestricted",  engine_ClientCmd_Unrestricted},
  {"Con_IsVisible",  engine_Con_IsVisible},
  {"CopyFrameBufferToMaterial",   engine_CopyFrameBufferToMaterial},
  {"CullBox",   engine_CullBox},
  {"DoesBoxTouchAreaFrustum",   engine_DoesBoxTouchAreaFrustum},
  {"DrawPortals",   engine_DrawPortals},
  {"EngineStats_BeginFrame",   engine_EngineStats_BeginFrame},
  {"EngineStats_EndFrame",   engine_EngineStats_EndFrame},
  {"GameLumpSize",   engine_GameLumpSize},
  {"GetAppID",   engine_GetAppID},
  {"GetDXSupportLevel", engine_GetDXSupportLevel},
  {"GetAddons", engine_GetAddons},
  {"GetGames", HL2SB_EngineGetGames},
  {"GetGamemodes", OPGM_EngineGetGamemodes},
  {"GetUserContent", engine_GetUserContent},
  {"GetContentSources", HL2SB_EngineGetContentSources},
  {"MountContentSource", HL2SB_EngineMountContentSource},
  {"SetContentMounted", HL2SB_EngineSetContentMounted},
  {"GetEngineBuildNumber",   engine_GetEngineBuildNumber},
  {"GetGameDirectory", engine_GetGameDirectory},
  {"ActiveGamemode", engine_ActiveGamemode},
  {"GetDemoPlaybackTimeScale", engine_GetDemoPlaybackTimeScale},
  {"GetDemoPlaybackTick", engine_GetDemoPlaybackTick},
  {"GetDemoPlaybackStartTick", engine_GetDemoPlaybackStartTick},
  {"GetDemoPlaybackTotalTicks", engine_GetDemoPlaybackTotalTicks},
  {"AbsoluteFrameTime", engine_AbsoluteFrameTime},
  {"GetLastTimeStamp", engine_GetLastTimeStamp},
  {"TickInterval",     engine_TickInterval},
  {"GetLevelName",   engine_GetLevelName},
  {"GetLightForPoint",   engine_GetLightForPoint},
  {"GetLightForPointFast",   engine_GetLightForPointFast},
  {"GetLocalPlayer",   engine_GetLocalPlayer},
  {"GetMainMenuBackgroundName",   engine_GetMainMenuBackgroundName},
  {"GetMapEntitiesString",   engine_GetMapEntitiesString},
  {"GetMaxClients",   engine_GetMaxClients},
  {"GetMostRecentSaveGame",   engine_GetMostRecentSaveGame},
  {"GetPlayerForUserID",   engine_GetPlayerForUserID},
  {"GetPlayerInfo",   engine_GetPlayerInfo},
  {"GetProductVersionString",   engine_GetProductVersionString},
  {"GetScreenAspectRatio",     engine_GetScreenAspectRatio},
  {"GetScreenSize",     engine_GetScreenSize},
  {"GetUILanguage",     engine_GetUILanguage},
  {"GrabPreColorCorrectedFrame",     engine_GrabPreColorCorrectedFrame},
  {"IsBoxInViewCluster",     engine_IsBoxInViewCluster},
  {"IsBoxVisible",     engine_IsBoxVisible},
  {"IsConnected", engine_IsConnected},
  {"IsDrawingLoadingImage",   engine_IsDrawingLoadingImage},
  {"IsHammerRunning",   engine_IsHammerRunning},
  {"IsHLTV",  engine_IsHLTV},
  {"IsInEditMode",  engine_IsInEditMode},
  {"IsInGame",  engine_IsInGame},
  {"IsLevelMainMenuBackground",  engine_IsLevelMainMenuBackground},
  {"IsLowViolence",  engine_IsLowViolence},
  {"IsOccluded",  engine_IsOccluded},
  {"IsPaused",  engine_IsPaused},
  {"IsPlayingDemo",  engine_IsPlayingDemo},
  {"IsPlayingTimeDemo",  engine_IsPlayingTimeDemo},
  {"IsRecordingDemo",  engine_IsRecordingDemo},
  {"IsSaveInProgress",   engine_IsSaveInProgress},
  {"IsSkyboxVisibleFromPoint",   engine_IsSkyboxVisibleFromPoint},
  {"IsTakingScreenshot",   engine_IsTakingScreenshot},
  {"Key_BindingForKey",   engine_Key_BindingForKey},
  {"Key_LookupBinding",   engine_Key_LookupBinding},
  {"LevelLeafCount",   engine_LevelLeafCount},
  {"LightStyleValue",   engine_LightStyleValue},
  {"LinearToGamma",   engine_LinearToGamma},
  {"MapHasHDRLighting",   engine_MapHasHDRLighting},
  {"MapLoadFailed",   engine_MapLoadFailed},
  {"OnStorageDeviceDetached",   engine_OnStorageDeviceDetached},
  {"REMOVED_SteamProcessCall",   engine_REMOVED_SteamProcessCall},
  {"ResetDemoInterpolation",   engine_ResetDemoInterpolation},
  {"SentenceGroupIndexFromName",   engine_SentenceGroupIndexFromName},
  {"SentenceGroupNameFromIndex",   engine_SentenceGroupNameFromIndex},
  {"SentenceIndexFromName",   engine_SentenceIndexFromName},
  {"SentenceLength",   engine_SentenceLength},
  {"SentenceNameFromIndex",   engine_SentenceNameFromIndex},
  {"ServerCmd",   engine_ServerCmd},
  {"SetMapLoadFailed",   engine_SetMapLoadFailed},
  {"SetRestrictClientCommands",   engine_SetRestrictClientCommands},
  {"SetRestrictServerCommands",   engine_SetRestrictServerCommands},
  {"Sound_ExtraUpdate",   engine_Sound_ExtraUpdate},
  {"StartKeyTrapMode",   engine_StartKeyTrapMode},
  {"StartXboxExitingProcess",   engine_StartXboxExitingProcess},
  {"SupportsHDR",   engine_SupportsHDR},
  {"Time",   engine_Time},
  {NULL, NULL}
};


/*
** Open engine library
*/
LUALIB_API int luaopen_engine (lua_State *L) {
  luaL_register(L, LUA_ENGINELIBNAME, enginelib);
  if ( L == LGameUI ) {
    lua_pushcfunction( L, engine_CurrentServerAddress );
    lua_setfield( L, -2, "CurrentServerAddress" );
    if ( HL2SB_IsGarrysModGameDirectory() ) {
      lua_pushcfunction( L, HL2SB_EngineSetMounted );
      lua_setfield( L, -2, "SetMounted" );
    }
    lua_pushcfunction( L, engine_GetLocalWorkshopContent );
    lua_setfield( L, -2, "GetLocalWorkshopContent" );
    lua_pushcfunction( L, menu_GetAddonStatus );
    lua_setglobal( L, "GetAddonStatus" );
  } else {
    lua_pushcfunction( L, engine_ServerFrameTime );
    lua_setfield( L, -2, "ServerFrameTime" );
    lua_pushcfunction( L, engine_WriteDupe );
    lua_setfield( L, -2, "WriteDupe" );
    lua_pushcfunction( L, engine_OpenDupe );
    lua_setfield( L, -2, "OpenDupe" );
  }
  return 1;
}

