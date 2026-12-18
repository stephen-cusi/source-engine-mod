//========= Copyright © 1996-2005, Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//
//=============================================================================//
#define lrecipientfilter_cpp

#include "cbase.h"
#include "recipientfilter.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "lrecipientfilter.h"
#include "lbaseplayer_shared.h"
#include "mathlib/lvector.h"
#include "team.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

/*
** access functions (stack -> C)
*/


static lua_CRecipientFilter *OPGM_TestRecipientFilter(lua_State *L, int idx) {
  lua_CRecipientFilter **ppFilter = static_cast<lua_CRecipientFilter **>(luaL_testudata(L, idx, "CRecipientFilter"));
  if (ppFilter)
    return *ppFilter;

  lua_CPASFilter **ppPASFilter = static_cast<lua_CPASFilter **>(luaL_testudata(L, idx, "CPASFilter"));
  return ppPASFilter ? *ppPASFilter : NULL;
}


LUA_API lua_CRecipientFilter &lua_torecipientfilter (lua_State *L, int idx) {
  return luaL_checkrecipientfilter(L, idx);
}


LUA_API lua_CPASFilter &lua_topasfilter (lua_State *L, int idx) {
  return luaL_checkpasfilter(L, idx);
}



/*
** push functions (C -> stack)
*/


LUA_API void lua_pushrecipientfilter (lua_State *L, lua_CRecipientFilter &filter) {
  lua_CRecipientFilter **ppFilter = static_cast<lua_CRecipientFilter **>(lua_newuserdata(L, sizeof(*ppFilter)));
  *ppFilter = NULL;
  luaL_getmetatable(L, "CRecipientFilter");
  lua_setmetatable(L, -2);
  *ppFilter = new lua_CRecipientFilter();
  (*ppFilter)->CopyFrom(filter);
}


LUA_API void lua_pushpasfilter (lua_State *L, lua_CPASFilter &filter) {
  lua_CPASFilter **ppFilter = static_cast<lua_CPASFilter **>(lua_newuserdata(L, sizeof(*ppFilter)));
  *ppFilter = NULL;
  luaL_getmetatable(L, "CPASFilter");
  lua_setmetatable(L, -2);
  *ppFilter = new lua_CPASFilter();
  (*ppFilter)->CopyFrom(filter);
}


LUALIB_API lua_CRecipientFilter &luaL_checkrecipientfilter (lua_State *L, int narg) {
  lua_CRecipientFilter *pFilter = OPGM_TestRecipientFilter(L, narg);
  if (!pFilter)
    luaL_typerror(L, narg, "CRecipientFilter");
  return *pFilter;
}


LUALIB_API lua_CPASFilter &luaL_checkpasfilter (lua_State *L, int narg) {
  lua_CPASFilter **d = (lua_CPASFilter **)luaL_checkudata(L, narg, "CPASFilter");
  if (!*d)
    luaL_typerror(L, narg, "CPASFilter");
  return **d;
}


static int CRecipientFilter_AddAllPlayers (lua_State *L) {
  luaL_checkrecipientfilter(L, 1).AddAllPlayers();
  return 0;
}

static int CRecipientFilter_AddRecipient (lua_State *L) {
  luaL_checkrecipientfilter(L, 1).AddRecipient(luaL_checkplayer(L, 2));
  return 0;
}

static int CRecipientFilter_AddRecipientsByPAS (lua_State *L) {
  luaL_checkrecipientfilter(L, 1).AddRecipientsByPAS(luaL_checkvector(L, 2));
  return 0;
}

static int CRecipientFilter_AddRecipientsByPVS (lua_State *L) {
  luaL_checkrecipientfilter(L, 1).AddRecipientsByPVS(luaL_checkvector(L, 2));
  return 0;
}

static int CRecipientFilter_CopyFrom (lua_State *L) {
  luaL_checkrecipientfilter(L, 1).CopyFrom(luaL_checkrecipientfilter(L, 2));
  return 0;
}

static int CRecipientFilter_GetRecipientCount (lua_State *L) {
  lua_pushinteger(L, luaL_checkrecipientfilter(L, 1).GetRecipientCount());
  return 1;
}

static int CRecipientFilter_GetRecipientIndex (lua_State *L) {
  lua_pushinteger(L, luaL_checkrecipientfilter(L, 1).GetRecipientIndex(luaL_checkint(L, 2)));
  return 1;
}

static int CRecipientFilter_IgnorePredictionCull (lua_State *L) {
  lua_pushboolean(L, luaL_checkrecipientfilter(L, 1).IgnorePredictionCull());
  return 1;
}

static int CRecipientFilter_IsInitMessage (lua_State *L) {
  lua_pushboolean(L, luaL_checkrecipientfilter(L, 1).IsInitMessage());
  return 1;
}

static int CRecipientFilter_IsReliable (lua_State *L) {
  lua_pushboolean(L, luaL_checkrecipientfilter(L, 1).IsReliable());
  return 1;
}

static int CRecipientFilter_IsUsingPredictionRules (lua_State *L) {
  lua_pushboolean(L, luaL_checkrecipientfilter(L, 1).IsUsingPredictionRules());
  return 1;
}

static int CRecipientFilter_MakeInitMessage (lua_State *L) {
  luaL_checkrecipientfilter(L, 1).MakeInitMessage();
  return 0;
}

static int CRecipientFilter_MakeReliable (lua_State *L) {
  luaL_checkrecipientfilter(L, 1).MakeReliable();
  return 0;
}

static int CRecipientFilter_RemoveAllRecipients (lua_State *L) {
  luaL_checkrecipientfilter(L, 1).RemoveAllRecipients();
  return 0;
}

static int CRecipientFilter_RemoveRecipient (lua_State *L) {
  luaL_checkrecipientfilter(L, 1).RemoveRecipient(luaL_checkplayer(L, 2));
  return 0;
}

static int CRecipientFilter_RemoveRecipientByPlayerIndex (lua_State *L) {
  luaL_checkrecipientfilter(L, 1).RemoveRecipientByPlayerIndex(luaL_checkint(L, 2));
  return 0;
}

static int CRecipientFilter_RemoveRecipientsByPVS (lua_State *L) {
  luaL_checkrecipientfilter(L, 1).RemoveRecipientsByPVS(luaL_checkvector(L, 2));
  return 0;
}

static void OPGM_GetRecipientPlayers(lua_State *L, int nArg, CUtlVector<int> &players) {
  lua_CRecipientFilter *pFilter = OPGM_TestRecipientFilter(L, nArg);
  if (pFilter) {
    const int count = pFilter->GetRecipientCount();
    for (int i = 0; i < count; ++i)
      players.AddToTail(pFilter->GetRecipientIndex(i));
    return;
  }

  luaL_checktype(L, nArg, LUA_TTABLE);
  for (int i = 1; ; ++i) {
    lua_rawgeti(L, nArg, i);
    CBasePlayer *pPlayer = luaL_testudata(L, -1, LUA_BASEPLAYERLIBNAME) ? lua_toplayer(L, -1) : NULL;
    lua_pop(L, 1);
    if (!pPlayer)
      break;
    players.AddToTail(pPlayer->entindex());
  }
}

static int CRecipientFilter_AddPlayers (lua_State *L) {
  lua_CRecipientFilter &filter = luaL_checkrecipientfilter(L, 1);
  CUtlVector<int> players;
  OPGM_GetRecipientPlayers(L, 2, players);
  FOR_EACH_VEC(players, i) {
    CBasePlayer *pPlayer = UTIL_PlayerByIndex(players[i]);
    if (pPlayer)
      filter.AddRecipient(pPlayer);
  }
  return 0;
}

static int CRecipientFilter_RemovePlayers (lua_State *L) {
  lua_CRecipientFilter &filter = luaL_checkrecipientfilter(L, 1);
  CUtlVector<int> players;
  OPGM_GetRecipientPlayers(L, 2, players);
  FOR_EACH_VEC(players, i) {
    CBasePlayer *pPlayer = UTIL_PlayerByIndex(players[i]);
    if (pPlayer)
      filter.RemoveRecipient(pPlayer);
  }
  return 0;
}

static int CRecipientFilter_RemoveMismatchedPlayers (lua_State *L) {
  lua_CRecipientFilter &filter = luaL_checkrecipientfilter(L, 1);
  CUtlVector<int> players;
  OPGM_GetRecipientPlayers(L, 2, players);
  for (int i = filter.GetRecipientCount() - 1; i >= 0; --i) {
    const int playerIndex = filter.GetRecipientIndex(i);
    if (!players.HasElement(playerIndex))
      filter.RemoveRecipientByPlayerIndex(playerIndex);
  }
  return 0;
}

static void OPGM_RemoveMissingRecipients(lua_CRecipientFilter &filter) {
  for (int i = filter.GetRecipientCount() - 1; i >= 0; --i) {
    const int playerIndex = filter.GetRecipientIndex(i);
    if (!UTIL_PlayerByIndex(playerIndex))
      filter.RemoveRecipientByPlayerIndex(playerIndex);
  }
}

static int CRecipientFilter_GetCount (lua_State *L) {
  lua_CRecipientFilter &filter = luaL_checkrecipientfilter(L, 1);
  OPGM_RemoveMissingRecipients(filter);
  lua_pushinteger(L, filter.GetRecipientCount());
  return 1;
}

static int CRecipientFilter_GetPlayers (lua_State *L) {
  lua_CRecipientFilter &filter = luaL_checkrecipientfilter(L, 1);
  OPGM_RemoveMissingRecipients(filter);
  const int count = filter.GetRecipientCount();
  lua_createtable(L, count, 0);
  for (int i = 0; i < count; ++i) {
    lua_pushplayer(L, UTIL_PlayerByIndex(filter.GetRecipientIndex(i)));
    lua_rawseti(L, -2, i + 1);
  }
  return 1;
}

static int CRecipientFilter_RemoveRecipientsByPAS (lua_State *L) {
  lua_CRecipientFilter &filter = luaL_checkrecipientfilter(L, 1);
  CPASFilter pas( luaL_checkvector(L, 2) );
  for ( int i = 0; i < pas.GetRecipientCount(); i++ )
    filter.RemoveRecipientByPlayerIndex( pas.GetRecipientIndex( i ) );
  return 0;
}

static int CRecipientFilter_AddRecipientsByTeam (lua_State *L) {
  lua_CRecipientFilter &filter = luaL_checkrecipientfilter(L, 1);
  const int team = luaL_checkint(L, 2);
  for (int i = 1; i <= gpGlobals->maxClients; ++i) {
    CBasePlayer *pPlayer = UTIL_PlayerByIndex(i);
    if (pPlayer && pPlayer->GetTeamNumber() == team)
      filter.AddRecipient(pPlayer);
  }
  return 0;
}

static int CRecipientFilter_RemoveRecipientsByTeam (lua_State *L) {
  lua_CRecipientFilter &filter = luaL_checkrecipientfilter(L, 1);
  const int team = luaL_checkint(L, 2);
  for (int i = filter.GetRecipientCount() - 1; i >= 0; --i) {
    CBasePlayer *pPlayer = UTIL_PlayerByIndex(filter.GetRecipientIndex(i));
    if (pPlayer && pPlayer->GetTeamNumber() == team)
      filter.RemoveRecipient(pPlayer);
  }
  return 0;
}

static int CRecipientFilter_RemoveRecipientsNotOnTeam (lua_State *L) {
  lua_CRecipientFilter &filter = luaL_checkrecipientfilter(L, 1);
  const int team = luaL_checkint(L, 2);
  for (int i = filter.GetRecipientCount() - 1; i >= 0; --i) {
    CBasePlayer *pPlayer = UTIL_PlayerByIndex(filter.GetRecipientIndex(i));
    if (pPlayer && pPlayer->GetTeamNumber() != team)
      filter.RemoveRecipient(pPlayer);
  }
  return 0;
}

static int CRecipientFilter_Reset (lua_State *L) {
  luaL_checkrecipientfilter(L, 1).Reset();
  return 0;
}

static int CRecipientFilter_SetIgnorePredictionCull (lua_State *L) {
  luaL_checkrecipientfilter(L, 1).SetIgnorePredictionCull(luaL_checkboolean(L, 2));
  return 0;
}

static int CRecipientFilter_UsePredictionRules (lua_State *L) {
  luaL_checkrecipientfilter(L, 1).UsePredictionRules();
  return 0;
}

static int CRecipientFilter___gc (lua_State *L) {
  lua_CRecipientFilter **ppFilter = static_cast<lua_CRecipientFilter **>(luaL_checkudata(L, 1, "CRecipientFilter"));
  delete *ppFilter;
  *ppFilter = NULL;
  return 0;
}

static int CRecipientFilter___tostring (lua_State *L) {
  lua_CRecipientFilter &filter = luaL_checkrecipientfilter(L, 1);
  OPGM_RemoveMissingRecipients(filter);
  int n = filter.GetRecipientCount();
  if ( n == 0 )
    lua_pushstring( L, "CRecipientFilter [NULL]" );
  else
    lua_pushfstring( L, "CRecipientFilter [%d]", n );
  return 1;
}


static const luaL_Reg CRecipientFiltermeta[] = {
  {"AddAllPlayers", CRecipientFilter_AddAllPlayers},
  {"AddRecipient", CRecipientFilter_AddRecipient},
  {"AddRecipientsByPAS", CRecipientFilter_AddRecipientsByPAS},
  {"AddRecipientsByPVS", CRecipientFilter_AddRecipientsByPVS},
  {"CopyFrom", CRecipientFilter_CopyFrom},
  {"GetRecipientCount", CRecipientFilter_GetRecipientCount},
  {"GetRecipientIndex", CRecipientFilter_GetRecipientIndex},
  {"IgnorePredictionCull", CRecipientFilter_IgnorePredictionCull},
  {"IsInitMessage", CRecipientFilter_IsInitMessage},
  {"IsReliable", CRecipientFilter_IsReliable},
  {"IsUsingPredictionRules", CRecipientFilter_IsUsingPredictionRules},
  {"MakeInitMessage", CRecipientFilter_MakeInitMessage},
  {"MakeReliable", CRecipientFilter_MakeReliable},
  {"RemoveAllRecipients", CRecipientFilter_RemoveAllRecipients},
  {"RemoveRecipient", CRecipientFilter_RemoveRecipient},
  {"RemoveRecipientByPlayerIndex", CRecipientFilter_RemoveRecipientByPlayerIndex},
  {"RemoveRecipientsByPVS", CRecipientFilter_RemoveRecipientsByPVS},
  {"Reset", CRecipientFilter_Reset},
  {"SetIgnorePredictionCull", CRecipientFilter_SetIgnorePredictionCull},
  {"UsePredictionRules", CRecipientFilter_UsePredictionRules},
  {"AddPlayer", CRecipientFilter_AddRecipient},
  {"AddPlayers", CRecipientFilter_AddPlayers},
  {"GetCount", CRecipientFilter_GetCount},
  {"RemovePlayer", CRecipientFilter_RemoveRecipient},
  {"RemovePlayers", CRecipientFilter_RemovePlayers},
  {"RemoveMismatchedPlayers", CRecipientFilter_RemoveMismatchedPlayers},
  {"RemoveAllPlayers", CRecipientFilter_RemoveAllRecipients},
  {"AddPVS", CRecipientFilter_AddRecipientsByPVS},
  {"RemovePVS", CRecipientFilter_RemoveRecipientsByPVS},
  {"AddPAS", CRecipientFilter_AddRecipientsByPAS},
  {"RemovePAS", CRecipientFilter_RemoveRecipientsByPAS},
  {"AddRecipientsByTeam", CRecipientFilter_AddRecipientsByTeam},
  {"RemoveRecipientsByTeam", CRecipientFilter_RemoveRecipientsByTeam},
  {"RemoveRecipientsNotOnTeam", CRecipientFilter_RemoveRecipientsNotOnTeam},
  {"GetPlayers", CRecipientFilter_GetPlayers},
  {"__gc", CRecipientFilter___gc},
  {"__tostring", CRecipientFilter___tostring},
  {NULL, NULL}
};


static int luasrc_CRecipientFilter (lua_State *L) {
  CRecipientFilter filter;
  if (!lua_toboolean(L, 1))
    filter.MakeReliable();
  lua_pushrecipientfilter(L, filter);
  return 1;
}


static const luaL_Reg CRecipientFilter_funcs[] = {
  {"CRecipientFilter", luasrc_CRecipientFilter},
  {"RecipientFilter", luasrc_CRecipientFilter},
  {NULL, NULL}
};


/*
** Open CRecipientFilter object
*/
LUALIB_API int luaopen_CRecipientFilter (lua_State *L) {
  luaL_newmetatable(L, LUA_RECIPIENTFILTERLIBNAME);
  luaL_register(L, NULL, CRecipientFiltermeta);
  lua_pushvalue(L, -1);  /* push metatable */
  lua_setfield(L, -2, "__index");  /* metatable.__index = metatable */
  lua_pushstring(L, "recipientfilter");
  lua_setfield(L, -2, "__type");  /* metatable.__type = "recipientfilter" */
  luaL_register(L, "_G", CRecipientFilter_funcs);
  lua_pop(L, 1);
  return 1;
}


static int CPASFilter___index (lua_State *L) {
  lua_getmetatable(L, 1);
  lua_pushvalue(L, 2);
  lua_gettable(L, -2);
  if (lua_isnil(L, -1)) {
    lua_pop(L, 2);
    luaL_getmetatable(L, "CRecipientFilter");
    lua_pushvalue(L, 2);
    lua_gettable(L, -2);
  }
  return 1;
}

static int CPASFilter___gc (lua_State *L) {
  lua_CPASFilter **ppFilter = static_cast<lua_CPASFilter **>(luaL_checkudata(L, 1, "CPASFilter"));
  delete *ppFilter;
  *ppFilter = NULL;
  return 0;
}

static int CPASFilter___tostring (lua_State *L) {
  lua_pushfstring(L, "CPASFilter: %p", luaL_checkudata(L, 1, "CPASFilter"));
  return 1;
}


static const luaL_Reg CPASFiltermeta[] = {
  {"__index", CPASFilter___index},
  {"__gc", CPASFilter___gc},
  {"__tostring", CPASFilter___tostring},
  {NULL, NULL}
};


static int luasrc_CPASFilter (lua_State *L) {
  CPASFilter filter(luaL_checkvector(L, 1));
  lua_pushpasfilter(L, filter);
  return 1;
}


static const luaL_Reg CPASFilter_funcs[] = {
  {"CPASFilter", luasrc_CPASFilter},
  {NULL, NULL}
};


/*
** Open CPASFilter object
*/
LUALIB_API int luaopen_CPASFilter (lua_State *L) {
  luaL_newmetatable(L, LUA_PASFILTERLIBNAME);
  luaL_register(L, NULL, CPASFiltermeta);
  lua_pushstring(L, "recipientfilter");
  lua_setfield(L, -2, "__type");  /* metatable.__type = "recipientfilter" */
  luaL_register(L, "_G", CPASFilter_funcs);
  lua_pop(L, 1);
  return 1;
}