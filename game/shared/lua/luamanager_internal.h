//===== Copyright © 1996-2005, Valve Corporation, All rights reserved. ======//
//
// Purpose: Internal declarations shared only by luamanager*.cpp translation
//          units. Do NOT include this from public headers or unrelated files.
//
//===========================================================================//

#ifndef LUAMANAGER_INTERNAL_H
#define LUAMANAGER_INTERNAL_H
#ifdef _WIN32
#pragma once
#endif

#include "luamanager.h"

// Shared internal helpers owned by luamanager.cpp
int HL2SB_RunStringCore( lua_State *L, const char *pszCode, const char *pszIdentifier, bool bReportError );

#ifdef CLIENT_DLL
bool HL2SB_ClientLuaRequiresServerApproval( lua_State *state );

// Client Steam Workshop (steamworks.*) bindings (luamanager_workshop.cpp)
void HL2SB_OpenWorkshopLibrary( lua_State *L );
void HL2SB_ClearWorkshopRequests( lua_State *state );

// Preview download helpers (defined in lua_http.cpp)
int HL2SB_WorkshopDownloadPreview( lua_State *state );
void HL2SB_WorkshopCancelPreviewDownloads( lua_State *state );
#endif

#endif // LUAMANAGER_INTERNAL_H
