//===== Copyright © 1996-2005, Valve Corporation, All rights reserved. ======//
//
// Purpose: Client Steam Workshop (steamworks.*) Lua library bindings.
//          Extracted from luamanager.cpp without behavior changes.
//
//===========================================================================//

#include "cbase.h"

#ifdef CLIENT_DLL
#include "igamesystem.h"
#include "steam/isteamfriends.h"
#include "steam/steam_api.h"
#include "luamanager_internal.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

#if !defined( NO_STEAM )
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
#endif // !NO_STEAM

void OPGM_PushLocalWorkshopFileInfo( lua_State *state, const char *id );

class COPGMLocalWorkshopRequests : public CAutoGameSystemPerFrame
{
public:
  void Enqueue( lua_State *state, uint64 id, int callback )
  {
    Request request = { state, id, callback };
    m_Queued.AddToTail( request );
  }

  void Update( float ) override
  {
    m_Active.Swap( m_Queued );
    for ( int i = 0; i < m_Active.Count(); ++i )
    {
      const Request request = m_Active[i];
      if ( !request.state )
        continue;

      m_Active[i].state = NULL;
      lua_rawgeti( request.state, LUA_REGISTRYINDEX, request.callback );
      luaL_unref( request.state, LUA_REGISTRYINDEX, request.callback );
      char id[32];
      Q_snprintf( id, sizeof( id ), "%llu", static_cast<unsigned long long>( request.id ) );
      OPGM_PushLocalWorkshopFileInfo( request.state, id );
      luasrc_pcall( request.state, 1, 0, 0 );
    }
    m_Active.RemoveAll();
  }

  void Clear( lua_State *state )
  {
    for ( int i = m_Queued.Count() - 1; i >= 0; --i )
    {
      if ( m_Queued[i].state == state )
      {
        luaL_unref( state, LUA_REGISTRYINDEX, m_Queued[i].callback );
        m_Queued.Remove( i );
      }
    }
    for ( int i = 0; i < m_Active.Count(); ++i )
    {
      if ( m_Active[i].state == state )
      {
        luaL_unref( state, LUA_REGISTRYINDEX, m_Active[i].callback );
        m_Active[i].state = NULL;
      }
    }
  }

private:
  struct Request
  {
    lua_State *state;
    uint64 id;
    int callback;
  };

  CUtlVector<Request> m_Queued;
  CUtlVector<Request> m_Active;
};

static COPGMLocalWorkshopRequests s_OPGMLocalWorkshopRequests;

void HL2SB_ClearWorkshopRequests( lua_State *state )
{
  s_OPGMLocalWorkshopRequests.Clear( state );
#if !defined( NO_STEAM )
  s_LuaWorkshopRequests.Clear( state );
#endif
}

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

static int OPGM_QueueLocalWorkshopFileInfo( lua_State *L, uint64 id )
{
  lua_pushvalue( L, 2 );
  // The gameplay realm owns the registry even when a coroutine issues the request.
  s_OPGMLocalWorkshopRequests.Enqueue( ::L, id, luaL_ref( L, LUA_REGISTRYINDEX ) );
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
  if ( !ugc )
    return OPGM_QueueLocalWorkshopFileInfo( L, id );

  PublishedFileId_t published = id;
  UGCQueryHandle_t query = ugc->CreateQueryUGCDetailsRequest( &published, 1 );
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
  if ( query != k_UGCQueryHandleInvalid && call == k_uAPICallInvalid )
  {
    ugc->ReleaseQueryUGCRequest( query );
    query = k_UGCQueryHandleInvalid;
  }
  lua_pushvalue( L, 2 );
  CLuaWorkshopFileInfo *request = new CLuaWorkshopFileInfo(
    ::L, ugc, query, luaL_ref( L, LUA_REGISTRYINDEX ) );
  s_LuaWorkshopRequests.m_Requests.AddToTail( request );
  if ( call != k_uAPICallInvalid )
    request->m_Result.Set( call, request, &CLuaWorkshopFileInfo::Complete );
  return 0;
#else
  return OPGM_QueueLocalWorkshopFileInfo( L, id );
#endif
}

void HL2SB_OpenWorkshopLibrary( lua_State *L )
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

#endif // CLIENT_DLL
