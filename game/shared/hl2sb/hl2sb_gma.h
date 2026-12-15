//========== Copyleft (c) 2026, HL2SB, Some rights reserved. ===========//
//
// Purpose: Garry's Mod .gma addon archive support for HL2SB.
//
// $NoKeywords: $
//===========================================================================//

#ifndef HL2SB_GMA_H
#define HL2SB_GMA_H
#ifdef _WIN32
#pragma once
#endif

#include <string>

// Mounts local, copied and linked Workshop archives READ-ONLY and IN PLACE. The
// filesystem treats each .gma as a search path of its
// own (CGmaPackFile in filesystem_stdio.dll) and reads files on demand straight
// out of the archive - nothing is extracted to disk.
//
//   * each archive is added to the MOD and GAME search paths, so Lua,
//     materials, models and everything else resolve in the same session,
//   * mounting is idempotent (same archive + same path ID = no-op).
//
// Everything is defensive: a truncated, malformed or hostile archive produces a
// warning inside the filesystem and is skipped.
//
// Safe (and harmless) to call from both the client and the server DLL, and
// again whenever an addon is re-enabled in the main menu.  Both realms must
// call it before their Lua passes so an addon's Lua is picked up as early as
// possible.
void HL2SB_MountGMAAddons( bool bReportWorkshop = false );

// Numeric Workshop directories contain archives mounted directly from disk.
bool HL2SB_IsWorkshopAddonId( const char *name );
bool HL2SB_IsWorkshopAddonDirectory( const char *pszName );
void HL2SB_UnmountWorkshopAddon( const char *pszName );
bool HL2SB_ExtractLegacyWorkshopBin( const char *pszSource, const char *pszDestination );

struct lua_State;
struct HL2SBLocalGMAMetadata
{
	std::string title;
	std::string description;
	std::string type;
	std::string tags; // Comma-separated for display.
	std::string author;
};

// Reads the metadata from a plain archive on disk without mounting it.
bool HL2SB_ReadLocalGMAMetadata( const char *absolutePath, HL2SBLocalGMAMetadata &metadata );
bool HL2SB_IsValidGMAArchive( const char *absolutePath );
bool HL2SB_IsValidLegacyBinArchive( const char *absolutePath );
bool HL2SB_IsPathSymlink( const char *path );
bool HL2SB_IsBrokenSymlink( const char *path );
std::string HL2SB_GetSymlinkTarget( const char *path );
bool HL2SB_WorkshopScriptSource( const char *path, char *title, size_t titleSize, char *id, size_t idSize );
void HL2SB_AppendMountedWorkshopAddons( lua_State *L, int firstIndex );
void HL2SB_PushLocalWorkshopContent( lua_State *L, const char *gameDirectory, bool includeMetadata = false );
bool HL2SB_ReadWorkshopMetadata( const char *gameDirectory, const char *id, HL2SBLocalGMAMetadata &metadata );
bool HL2SB_HasLocalWorkshopContent( const char *gameDirectory, const char *id );

// HL2SB: is this addon switched off in <gamedir>/addons_disabled.txt?  The list
// is written by the main menu's Addons dialog (lua/gameui/addonsdialog.lua);
// MountAddons() uses it to skip folders, HL2SB_MountGMAAddons() to skip
// archives.
bool HL2SB_IsAddonDisabled( const char *pszAddonName );
bool HL2SB_IsWorkshopAddonDisabled( const char *id );

#endif // HL2SB_GMA_H
