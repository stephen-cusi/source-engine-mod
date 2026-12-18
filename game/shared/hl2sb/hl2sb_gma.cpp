//========== Copyleft (c) 2026, HL2SB, Some rights reserved. ===========//
//
// Purpose: Garry's Mod .gma addon archive support for HL2SB.
//
//   Addons dropped into addons/<name>.gma are mounted READ-ONLY and IN PLACE,
//   GMod style: the filesystem (CGmaPackFile, filesystem_stdio.dll) treats each
//   archive as a search path of its own and reads files on demand straight out
//   of it - nothing is ever extracted to disk.
//
//   This file finds local archives and copied or linked Workshop uploads, then calls filesystem->AddSearchPath()
//   for each archive on the MOD and GAME search paths; the ".gma" extension is
//   routed to the pack-file mounter inside AddSearchPathInternal().  Mounting
//   is idempotent (same archive + same path ID = no-op), so calling this from
//   both realms and again on addon re-enable is safe and cheap.
//
//   Workshop downloads that are not stored as a plain archive arrive as
//   "<ugcid>_legacy.bin"; those are decompressed once into
//   <gamedir>/cache/workshop/<workshopid>.gma and mounted from there.

//
//===========================================================================//

#include "cbase.h"
#include "filesystem.h"
#include "utlstring.h"
#include "utlvector.h"
#include "tier0/icommandline.h"
#include "tier1/keyvaluesjson.h"
#include "tier1/lzmaDecoder.h"
#include <stdio.h>
#include "lua.hpp"
#include <algorithm>
#include <string>
#include <vector>
#include <set>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "hl2sb_gma.h"

// memdbgon must be the last include file in a .cpp file!!!
extern ConVar hl2sb_dev_msgs;

#include "tier0/memdbgon.h"

#ifdef _WIN32
static std::wstring Utf8ToWideGma( const char *text )
{
	if ( !text || !text[0] )
		return std::wstring();
	const int len = MultiByteToWideChar( CP_UTF8, 0, text, -1, NULL, 0 );
	if ( len <= 1 )
		return std::wstring();
	std::wstring out( static_cast<size_t>( len ), L'\0' );
	MultiByteToWideChar( CP_UTF8, 0, text, -1, &out[0], len );
	out.resize( static_cast<size_t>( len - 1 ) );
	return out;
}

static std::string WideToUtf8Gma( const wchar_t *text, int charCount = -1 )
{
	if ( !text || ( charCount == 0 ) || ( charCount < 0 && !text[0] ) )
		return std::string();
	const int len = WideCharToMultiByte( CP_UTF8, 0, text, charCount, NULL, 0, NULL, NULL );
	if ( len <= 0 )
		return std::string();
	std::string out( static_cast<size_t>( len ), '\0' );
	WideCharToMultiByte( CP_UTF8, 0, text, charCount, &out[0], len, NULL, NULL );
	if ( charCount < 0 && !out.empty() && out.back() == '\0' )
		out.pop_back();
	return out;
}

struct HL2SBReparseReadHeader
{
	DWORD ReparseTag;
	WORD ReparseDataLength;
	WORD Reserved;
	WORD SubstituteNameOffset;
	WORD SubstituteNameLength;
	WORD PrintNameOffset;
	WORD PrintNameLength;
};
#else
static std::string CleanSymlinkQueryPath( const char *path )
{
	std::string out = path ? path : "";
	while ( out.size() > 1 && ( out.back() == '/' || out.back() == '\\' ) )
		out.pop_back();
	return out;
}
#endif

bool HL2SB_IsPathSymlink( const char *path )
{
	if ( !path || !path[0] )
		return false;
#ifdef _WIN32
	const std::wstring wpath = Utf8ToWideGma( path );
	const DWORD attr = wpath.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW( wpath.c_str() );
	return attr != INVALID_FILE_ATTRIBUTES && ( attr & FILE_ATTRIBUTE_REPARSE_POINT ) != 0;
#else
	const std::string clean = CleanSymlinkQueryPath( path );
	struct stat lst;
	return !clean.empty() && lstat( clean.c_str(), &lst ) == 0 && S_ISLNK( lst.st_mode );
#endif
}

bool HL2SB_IsBrokenSymlink( const char *path )
{
	if ( !path || !path[0] )
		return false;
#ifdef _WIN32
	const std::wstring wpath = Utf8ToWideGma( path );
	if ( wpath.empty() )
		return false;
	const DWORD attr = GetFileAttributesW( wpath.c_str() );
	if ( attr == INVALID_FILE_ATTRIBUTES || !( attr & FILE_ATTRIBUTE_REPARSE_POINT ) )
		return false;
	HANDLE hTarget = CreateFileW( wpath.c_str(), 0,
		FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
		OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL );
	if ( hTarget == INVALID_HANDLE_VALUE )
		return true;
	CloseHandle( hTarget );
	return false;
#else
	const std::string clean = CleanSymlinkQueryPath( path );
	struct stat lst;
	if ( clean.empty() || lstat( clean.c_str(), &lst ) != 0 || !S_ISLNK( lst.st_mode ) )
		return false;
	struct stat st;
	return stat( clean.c_str(), &st ) != 0;
#endif
}

std::string HL2SB_GetSymlinkTarget( const char *path )
{
	if ( !path || !path[0] )
		return std::string();
#ifdef _WIN32
	const std::wstring wpath = Utf8ToWideGma( path );
	if ( wpath.empty() )
		return std::string();
	HANDLE hLink = CreateFileW( wpath.c_str(), 0,
		FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
		OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL );
	if ( hLink == INVALID_HANDLE_VALUE )
		return std::string();

	std::vector<BYTE> buf( 16384, 0 );
	DWORD returned = 0;
	const BOOL ok = DeviceIoControl( hLink, FSCTL_GET_REPARSE_POINT, NULL, 0,
		&buf[0], static_cast<DWORD>( buf.size() ), &returned, NULL );
	CloseHandle( hLink );
	if ( !ok || returned < sizeof( HL2SBReparseReadHeader ) )
		return std::string();

	const HL2SBReparseReadHeader *hdr = reinterpret_cast<const HL2SBReparseReadHeader *>( &buf[0] );
	size_t pathBufferOffset = 0;
	if ( hdr->ReparseTag == IO_REPARSE_TAG_MOUNT_POINT )
		pathBufferOffset = sizeof( HL2SBReparseReadHeader );
	else if ( hdr->ReparseTag == IO_REPARSE_TAG_SYMLINK )
		pathBufferOffset = sizeof( HL2SBReparseReadHeader ) + sizeof( ULONG );
	else
		return std::string();

	const BYTE *pathBytes = &buf[0] + pathBufferOffset;
	const size_t availBytes = returned > pathBufferOffset ? ( returned - pathBufferOffset ) : 0;
	WORD nameOffset = hdr->PrintNameOffset;
	WORD nameLength = hdr->PrintNameLength;
	if ( nameLength == 0 || static_cast<size_t>( nameOffset ) + nameLength > availBytes )
	{
		nameOffset = hdr->SubstituteNameOffset;
		nameLength = hdr->SubstituteNameLength;
	}
	if ( nameLength == 0 || static_cast<size_t>( nameOffset ) + nameLength > availBytes )
		return std::string();

	const wchar_t *wtarget = reinterpret_cast<const wchar_t *>( pathBytes + nameOffset );
	int wchars = static_cast<int>( nameLength / sizeof( wchar_t ) );
	if ( wchars > 4 && wcsncmp( wtarget, L"\\??\\", 4 ) == 0 )
	{
		wtarget += 4;
		wchars -= 4;
	}
	std::string utf8 = WideToUtf8Gma( wtarget, wchars );
	std::replace( utf8.begin(), utf8.end(), '\\', '/' );
	return utf8;
#else
	const std::string clean = CleanSymlinkQueryPath( path );
	if ( clean.empty() )
		return std::string();
	char buf[MAX_PATH * 2];
	const ssize_t len = readlink( clean.c_str(), buf, sizeof( buf ) - 1 );
	if ( len <= 0 )
		return std::string();
	buf[len] = '\0';
	return std::string( buf );
#endif
}

bool HL2SB_IsWorkshopAddonId( const char *name )
{
	if ( !name || name[0] < '1' || name[0] > '9' )
		return false;
	const size_t length = strspn( name, "0123456789" );
	return name[length] == '\0' && ( length < 20 ||
		( length == 20 && strcmp( name, "18446744073709551615" ) <= 0 ) );
}

static bool IsGmaName( const char *name )
{
	const char *extension = V_GetFileExtension( name );
	return extension && !V_stricmp( extension, "gma" );
}

static std::string WorkshopIdFromFileName( const std::string &name )
{
	if ( !IsGmaName( name.c_str() ) )
		return std::string();
	const std::string id = name.substr( 0, name.size() - 4 );
	return HL2SB_IsWorkshopAddonId( id.c_str() ) ? id : std::string();
}

static std::string NormalizeGameDirectory( const char *directory )
{
	if ( !directory || !V_IsAbsolutePath( directory ) )
		return std::string();

	std::string path( directory );
	std::replace( path.begin(), path.end(), '\\', '/' );
	const size_t last = path.find_last_not_of( '/' );
	if ( last == std::string::npos )
		return std::string();
	path.resize( last + 1 );
	return path;
}

static std::string CurrentGameDirectory()
{
	if ( !engine )
		return std::string();
#ifdef CLIENT_DLL
	return NormalizeGameDirectory( engine->GetGameDirectory() );
#else
	char gameDirectory[MAX_PATH] = { 0 };
	engine->GetGameDir( gameDirectory, sizeof( gameDirectory ) );
	return NormalizeGameDirectory( gameDirectory );
#endif
}

struct WorkshopContentRoot
{
	std::string absolute;
	std::string relative;
};

// Prefer the existing Workshop root when both layouts carry the same item.
static std::vector<WorkshopContentRoot> LocalWorkshopRoots( const std::string &gameDirectory )
{
	const size_t separator = gameDirectory.rfind( '/' );
	if ( separator == std::string::npos || separator + 1 == gameDirectory.size() )
		return {};

	const std::string base = gameDirectory.substr( 0, separator + 1 );
	const std::string mod = gameDirectory.substr( separator + 1 );
	const std::string workshop = "content/workshop/" + mod;
	const std::string content = "content/" + mod;
	return { { base + workshop, workshop }, { base + content, content } };
}

static std::string WorkshopIdUnderRoot( const std::string &path, const std::string &root, bool allowSubdirectory )
{
	if ( path.size() <= root.size() || path[root.size()] != '/' ||
#ifdef _WIN32
		V_strnicmp( path.c_str(), root.c_str(), root.size() ) != 0 )
#else
		path.compare( 0, root.size(), root ) != 0 )
#endif
		return std::string();

	const size_t firstStart = root.size() + 1;
	const size_t next = path.find( '/', firstStart );
	const std::string first = path.substr( firstStart, next - firstStart );
	if ( !allowSubdirectory || !HL2SB_IsWorkshopAddonId( first.c_str() ) || next == std::string::npos )
		return WorkshopIdFromFileName( first );

	const size_t archiveStart = next + 1;
	const size_t archiveEnd = path.find( '/', archiveStart );
	return IsGmaName( path.substr( archiveStart, archiveEnd - archiveStart ).c_str() ) ? first : std::string();
}

static std::string WorkshopIdForPath( const std::string &path, const std::string &gameDirectory,
	const std::vector<WorkshopContentRoot> &roots, size_t &fileStart )
{
	const bool absolute = V_IsAbsolutePath( path.c_str() );
	for ( const WorkshopContentRoot &root : roots )
	{
		const std::string &prefix = absolute ? root.absolute : root.relative;
		const std::string id = WorkshopIdUnderRoot( path, prefix, true );
		if ( !id.empty() )
		{
			fileStart = prefix.size() - root.relative.size();
			return id;
		}
	}

	if ( absolute && gameDirectory.empty() )
		return std::string();
	const std::string prefix = absolute ? gameDirectory + "/" : std::string();
	fileStart = prefix.size();
	std::string id = WorkshopIdUnderRoot( path, prefix + "addons", true );
	if ( id.empty() )
		id = WorkshopIdUnderRoot( path, prefix + "cache/workshop", false );
	return id;
}

// Resolve the pack selected by the filesystem, not another addon with the same Lua path.
bool HL2SB_WorkshopScriptSource( const char *path, char *title, size_t titleSize, char *id, size_t idSize )
{
	std::string archive( path );
	std::replace( archive.begin(), archive.end(), '\\', '/' );
	const char *ext = V_stristr( archive.c_str(), ".gma/" );
	if ( !ext )
		return false;
	archive.resize( ext - archive.c_str() + 4 );
	const std::string gameDirectory = CurrentGameDirectory();
	size_t fileStart;
	const std::string wsid = WorkshopIdForPath( archive, gameDirectory, LocalWorkshopRoots( gameDirectory ), fileStart );
	if ( wsid.empty() || wsid.size() >= idSize )
		return false;

	HL2SBLocalGMAMetadata metadata;
	HL2SB_ReadLocalGMAMetadata( archive.c_str(), metadata );
	V_strncpy( title, metadata.title.empty() ? wsid.c_str() : metadata.title.c_str(), titleSize );
	V_strncpy( id, wsid.c_str(), idSize );
	return true;
}

bool OPGM_PushWorkshopPackInfo( lua_State *L, const char *pszPackedPath )
{
	std::string archive( pszPackedPath );
	std::replace( archive.begin(), archive.end(), '\\', '/' );
	const char *pszExt = V_stristr( archive.c_str(), ".gma/" );
	if ( !pszExt )
		return false;
	archive.resize( pszExt - archive.c_str() + 4 );

	const std::string gameDirectory = CurrentGameDirectory();
	size_t nFileStart;
	const std::string id = WorkshopIdForPath( archive, gameDirectory, LocalWorkshopRoots( gameDirectory ), nFileStart );
	if ( id.empty() )
		return false;

	HL2SBLocalGMAMetadata metadata;
	HL2SB_ReadLocalGMAMetadata( archive.c_str(), metadata );
	lua_newtable( L );
	lua_pushnumber( L, static_cast<lua_Number>( V_strtoui64( id.c_str(), NULL, 10 ) ) );
	lua_setfield( L, -2, "ID" );
	lua_pushstring( L, archive.c_str() );
	lua_setfield( L, -2, "File" );
	lua_pushstring( L, metadata.title.empty() ? id.c_str() : metadata.title.c_str() );
	lua_setfield( L, -2, "Title" );
	// Offline archives have no workshop account metadata.
	lua_pushnumber( L, 0 );
	lua_setfield( L, -2, "Author" );
	return true;
}

// Use the same paths and item IDs as mounting, including for files inside packs.
bool HL2SB_IsDisabledWorkshopAddonPath( const char *path )
{
	if ( !path || !V_stristr( path, ".gma" ) )
		return false;

	std::string normalized( path );
	std::replace( normalized.begin(), normalized.end(), '\\', '/' );
	const std::string gameDirectory = CurrentGameDirectory();
	size_t fileStart;
	const std::string id = WorkshopIdForPath( normalized, gameDirectory, LocalWorkshopRoots( gameDirectory ), fileStart );
	return !id.empty() && HL2SB_IsWorkshopAddonDisabled( id.c_str() );
}

static void CollectGmas( const char *directory, CUtlVector< CUtlString > &archives, bool checkDisabled )
{
	char pattern[MAX_PATH];
	const int length = V_snprintf( pattern, sizeof( pattern ), "%s/*.gma", directory );
	if ( length < 0 || length >= (int)sizeof( pattern ) )
		return;
	FileFindHandle_t hFind = FILESYSTEM_INVALID_FIND_HANDLE;
	const char *pszFound = filesystem->FindFirstEx( pattern, V_IsAbsolutePath( directory ) ? NULL : "MOD", &hFind );
	while ( pszFound )
	{
		if ( pszFound[0] != '.' && !filesystem->FindIsDirectory( hFind ) && IsGmaName( pszFound ) )
		{
			std::string name( pszFound );
			const std::string key = name.substr( 0, name.size() - 4 );
			const bool disabled = checkDisabled && ( HL2SB_IsWorkshopAddonId( key.c_str() ) ?
				HL2SB_IsWorkshopAddonDisabled( key.c_str() ) : HL2SB_IsAddonDisabled( key.c_str() ) );
			if ( !disabled )
			{
				char path[MAX_PATH];
				const int pathLength = V_snprintf( path, sizeof( path ), "%s/%s", directory, name.c_str() );
				if ( pathLength >= 0 && pathLength < (int)sizeof( path ) )
					archives.AddToTail( CUtlString( path ) );
			}
		}
		pszFound = filesystem->FindNext( hFind );
	}
	if ( hFind != FILESYSTEM_INVALID_FIND_HANDLE )
		filesystem->FindClose( hFind );
}

//-----------------------------------------------------------------------------
// HL2SB: Workshop downloads that are not stored as a plain archive.
//
// Some Workshop uploads arrive as "<ugcid>_legacy.bin": the addon archive
// wrapped in a classic LZMA-alone stream (one properties byte, a 32-bit
// dictionary size, a 64-bit uncompressed size, then the raw LZMA data).
// Reference behavior: the archive is decompressed once into
// <gamedir>/cache/workshop/<workshopid>.gma and mounted from there, so the
// pack file itself never has to know about compression.
//
// Everything below goes through the filesystem interface and the engine's own
// stream decoder, so it behaves the same on every platform.
//-----------------------------------------------------------------------------
static bool IsLegacyBinName( const char *name )
{
	static const char kSuffix[] = "_legacy.bin";
	const size_t kSuffixLength = sizeof( kSuffix ) - 1;

	if ( !name )
		return false;

	const size_t length = strlen( name );
	return length > kSuffixLength && !V_stricmp( name + length - kSuffixLength, kSuffix );
}

// LZMA-alone header: properties (1) + dictionary size (4) + size (8).
static const int kLegacyBinHeaderSize = 13;
// What the stream decoder expects in front of the properties: two version
// bytes and a 16-bit properties size.
static const int kLegacyBinPrefixSize = 9;
static const int kLegacyBinBufferSize = 64 * 1024;

static bool ParseLegacyBinHeader( const unsigned char *pRaw, int nBytes, unsigned char *pProperties, uint64 *pUncompressedSize )
{
	if ( !pRaw || !pProperties || !pUncompressedSize || nBytes < kLegacyBinHeaderSize )
		return false;

	// lc/lp/pb packed into one byte; anything above this is not LZMA.
	if ( pRaw[0] >= 9 * 5 * 5 )
		return false;

	const uint32 nDictionarySize = (uint32)pRaw[1] | ( (uint32)pRaw[2] << 8 ) |
		( (uint32)pRaw[3] << 16 ) | ( (uint32)pRaw[4] << 24 );
	if ( nDictionarySize < ( 1u << 12 ) )
		return false;

	uint64 nSize = 0;
	for ( int i = 0; i < 8; ++i )
		nSize |= (uint64)pRaw[5 + i] << ( 8 * i );

	// The stream decoder works on 32-bit sizes; the reference behavior refuses
	// anything larger than that.
	if ( nSize == 0 || nSize > 0xFFFFFFFFull )
		return false;

	memcpy( pProperties, pRaw, 5 );
	*pUncompressedSize = nSize;
	return true;
}

static std::string WorkshopCacheArchivePath( const std::string &gameDirectory, const char *pszAddonId )
{
	if ( gameDirectory.empty() || !pszAddonId || !pszAddonId[0] )
		return std::string();

	return gameDirectory + "/cache/workshop/" + pszAddonId + ".gma";
}

// A cached archive is only reused when it is complete and really is a GMA.
static bool IsExtractedWorkshopArchive( const char *pszPath, uint64 nExpectedSize )
{
	if ( !filesystem || !pszPath )
		return false;

	FileHandle_t file = filesystem->Open( pszPath, "rb" );
	if ( file == FILESYSTEM_INVALID_HANDLE )
		return false;

	const int64 nSize = filesystem->Size( file );
	unsigned char magic[4] = { 0, 0, 0, 0 };
	const int nBytes = filesystem->Read( magic, sizeof( magic ), file );
	filesystem->Close( file );

	return nSize == (int64)nExpectedSize && nBytes == (int)sizeof( magic ) && !memcmp( magic, "GMAD", 4 );
}

// Decompresses through a temporary file, so a half written archive is never
// mounted by the other realm.
static bool ExtractLegacyWorkshopBin( const char *pszSource, const char *pszDestination,
	const unsigned char *pProperties, uint64 nUncompressedSize )
{
	if ( !filesystem || !pszSource || !pszDestination )
		return false;

	FileHandle_t hSource = filesystem->Open( pszSource, "rb" );
	if ( hSource == FILESYSTEM_INVALID_HANDLE )
		return false;

	const int64 nSourceSize = filesystem->Size( hSource );
	if ( nSourceSize <= kLegacyBinHeaderSize )
	{
		filesystem->Close( hSource );
		return false;
	}

	unsigned char rawHeader[kLegacyBinHeaderSize];
	if ( filesystem->Read( rawHeader, sizeof( rawHeader ), hSource ) != (int)sizeof( rawHeader ) )
	{
		filesystem->Close( hSource );
		return false;
	}

	char szTemporary[MAX_PATH];
	if ( V_snprintf( szTemporary, sizeof( szTemporary ), "%s.tmp", pszDestination ) < 0 )
	{
		filesystem->Close( hSource );
		return false;
	}

	FileHandle_t hDestination = filesystem->Open( szTemporary, "wb" );
	if ( hDestination == FILESYSTEM_INVALID_HANDLE )
	{
		filesystem->Close( hSource );
		return false;
	}

	const int64 nStreamSize = nSourceSize - kLegacyBinHeaderSize;

	CLZMAStream stream;
	stream.InitZIPHeader( (unsigned int)( nStreamSize + kLegacyBinPrefixSize ), (unsigned int)nUncompressedSize );

	unsigned char *pInput = new unsigned char[kLegacyBinBufferSize];
	unsigned char *pOutput = new unsigned char[kLegacyBinBufferSize];

	bool bResult = true;
	bool bPrefixPending = true;
	unsigned int nInputAvailable = 0;
	int64 nWritten = 0;

	while ( bResult && nWritten < (int64)nUncompressedSize )
	{
		if ( bPrefixPending )
		{
			// Two version bytes and a 16-bit properties size in front of the
			// five property bytes; the buffer is empty at this point.
			pInput[0] = 0;
			pInput[1] = 0;
			pInput[2] = 5;
			pInput[3] = 0;
			memcpy( pInput + 4, pProperties, 5 );
			nInputAvailable = kLegacyBinPrefixSize;
			bPrefixPending = false;
		}

		if ( nInputAvailable < (unsigned int)kLegacyBinBufferSize )
		{
			const int nRead = filesystem->Read( pInput + nInputAvailable,
				(int)( kLegacyBinBufferSize - nInputAvailable ), hSource );
			if ( nRead < 0 )
			{
				bResult = false;
				break;
			}
			nInputAvailable += (unsigned int)nRead;
		}

		unsigned int nConsumed = 0;
		unsigned int nProduced = 0;
		if ( !stream.Read( pInput, nInputAvailable, pOutput, (unsigned int)kLegacyBinBufferSize, nConsumed, nProduced ) ||
			nConsumed > nInputAvailable )
		{
			bResult = false;
			break;
		}

		if ( nConsumed > 0 && nConsumed < nInputAvailable )
			memmove( pInput, pInput + nConsumed, nInputAvailable - nConsumed );
		nInputAvailable -= nConsumed;

		if ( nProduced > 0 )
		{
			if ( filesystem->Write( pOutput, (int)nProduced, hDestination ) != (int)nProduced )
			{
				bResult = false;
				break;
			}
			nWritten += nProduced;
		}

		// No progress means the stream ended before the declared size.
		if ( nConsumed == 0 && nProduced == 0 )
			bResult = false;
	}

	delete [] pInput;
	delete [] pOutput;

	filesystem->Close( hDestination );
	filesystem->Close( hSource );

	if ( !bResult || nWritten != (int64)nUncompressedSize || !IsExtractedWorkshopArchive( szTemporary, nUncompressedSize ) )
	{
		filesystem->RemoveFile( szTemporary );
		return false;
	}

	// Another realm may have produced the same archive in the meantime.
#ifdef _WIN32
	const std::wstring wTmp = Utf8ToWideGma( szTemporary );
	const std::wstring wDst = Utf8ToWideGma( pszDestination );
	const bool moved = !wTmp.empty() && !wDst.empty() &&
		MoveFileExW( wTmp.c_str(), wDst.c_str(), MOVEFILE_REPLACE_EXISTING ) != 0;
#else
	const bool moved = rename( szTemporary, pszDestination ) == 0;
#endif
	if ( !moved )
	{
		const bool bAlreadyThere = IsExtractedWorkshopArchive( pszDestination, nUncompressedSize );
		filesystem->RemoveFile( szTemporary );
		return bAlreadyThere;
	}

	return true;
}

static bool EnsureWorkshopArchive( const char *pszSource, const char *pszDestination )
{
	if ( !filesystem || !pszSource || !pszDestination )
		return false;

	unsigned char properties[5] = { 0, 0, 0, 0, 0 };
	uint64 nUncompressedSize = 0;

	FileHandle_t hSource = filesystem->Open( pszSource, "rb" );
	if ( hSource == FILESYSTEM_INVALID_HANDLE )
		return false;

	unsigned char rawHeader[kLegacyBinHeaderSize];
	const int nBytes = filesystem->Read( rawHeader, sizeof( rawHeader ), hSource );
	filesystem->Close( hSource );

	if ( !ParseLegacyBinHeader( rawHeader, nBytes, properties, &nUncompressedSize ) )
	{
		Warning( "[HL2SB] workshop: '%s' is not a readable legacy Workshop archive\n", pszSource );
		return false;
	}

	// Reuse the cached archive while it still matches the download.
	if ( IsExtractedWorkshopArchive( pszDestination, nUncompressedSize ) &&
		filesystem->GetFileTime( pszDestination ) >= filesystem->GetFileTime( pszSource ) )
	{
		return true;
	}

	const std::string destination( pszDestination );
	const size_t separator = destination.rfind( '/' );
	if ( separator != std::string::npos )
		filesystem->CreateDirHierarchy( destination.substr( 0, separator ).c_str() );

	if ( hl2sb_dev_msgs.GetBool() )
		Msg( "[HL2SB] workshop: extracting '%s' (%llu bytes)\n", pszSource, (unsigned long long)nUncompressedSize );

	if ( !ExtractLegacyWorkshopBin( pszSource, pszDestination, properties, nUncompressedSize ) )
	{
		Warning( "[HL2SB] workshop: could not extract '%s'\n", pszSource );
		return false;
	}

	return true;
}

bool HL2SB_ExtractLegacyWorkshopBin( const char *pszSource, const char *pszDestination )
{
	return EnsureWorkshopArchive( pszSource, pszDestination );
}

static void CollectLegacyWorkshopBins( const char *directory, const char *pszAddonId, CUtlVector< CUtlString > &archives )
{
	if ( !filesystem || !pszAddonId || !HL2SB_IsWorkshopAddonId( pszAddonId ) )
		return;

	char pattern[MAX_PATH];
	const int length = V_snprintf( pattern, sizeof( pattern ), "%s/*_legacy.bin", directory );
	if ( length < 0 || length >= (int)sizeof( pattern ) )
		return;

	const std::string destination = WorkshopCacheArchivePath( CurrentGameDirectory(), pszAddonId );
	if ( destination.empty() )
		return;

	bool bAdded = false;

	FileFindHandle_t hFind = FILESYSTEM_INVALID_FIND_HANDLE;
	const char *pszFound = filesystem->FindFirstEx( pattern, V_IsAbsolutePath( directory ) ? NULL : "MOD", &hFind );
	while ( pszFound )
	{
		if ( pszFound[0] != '.' && !filesystem->FindIsDirectory( hFind ) && IsLegacyBinName( pszFound ) && !bAdded )
		{
			char path[MAX_PATH];
			const int pathLength = V_snprintf( path, sizeof( path ), "%s/%s", directory, pszFound );
			if ( pathLength >= 0 && pathLength < (int)sizeof( path ) &&
				EnsureWorkshopArchive( path, destination.c_str() ) )
			{
				archives.AddToTail( CUtlString( destination.c_str() ) );
				bAdded = true;
			}
		}
		pszFound = filesystem->FindNext( hFind );
	}
	if ( hFind != FILESYSTEM_INVALID_FIND_HANDLE )
		filesystem->FindClose( hFind );
}

static void CollectWorkshopAddonGmas( const char *id, CUtlVector< CUtlString > &archives )
{
	char directory[sizeof( "addons/" ) + 20];
	V_snprintf( directory, sizeof( directory ), "addons/%s", id );
	CollectGmas( directory, archives, false );
	CollectLegacyWorkshopBins( directory, id, archives );
}

static std::string FindFlatWorkshopArchive( const std::string &root, const std::string &id )
{
	const std::string path = root + "/" + id + ".gma";
	if ( path.size() >= MAX_PATH )
		return std::string();
	if ( filesystem->FileExists( path.c_str() ) && !filesystem->IsDirectory( path.c_str() ) )
		return path;

	// Preserve the actual extension spelling on case-sensitive filesystems.
	std::string archive;
	const std::string pattern = root + "/" + id + ".*";
	FileFindHandle_t find = FILESYSTEM_INVALID_FIND_HANDLE;
	for ( const char *name = filesystem->FindFirst( pattern.c_str(), &find ); name; name = filesystem->FindNext( find ) )
	{
		if ( !filesystem->FindIsDirectory( find ) && WorkshopIdFromFileName( name ) == id &&
			( archive.empty() || name < archive ) )
			archive = name;
	}
	if ( find != FILESYSTEM_INVALID_FIND_HANDLE )
		filesystem->FindClose( find );

	return archive.empty() ? archive : root + "/" + archive;
}

static void CollectExternalWorkshopGmas( const WorkshopContentRoot &root, const std::string &id,
	CUtlVector< CUtlString > &archives )
{
	const std::string directory = root.absolute + "/" + id;
	const int previousCount = archives.Count();
	CollectGmas( directory.c_str(), archives, false );
	CollectLegacyWorkshopBins( directory.c_str(), id.c_str(), archives );
	if ( archives.Count() == previousCount )
	{
		const std::string archive = FindFlatWorkshopArchive( root.absolute, id );
		if ( !archive.empty() )
			archives.AddToTail( CUtlString( archive.c_str() ) );
	}
}

struct MountedWorkshopArchive
{
	std::string path;
	std::string id;
	size_t fileStart;
};

static std::vector<MountedWorkshopArchive> GetMountedWorkshopArchives( const char *pathId = "GAME" );

static std::vector<std::string> FindWorkshopIds( const std::string &directory, const char *pathId, bool includeFlatArchives = false )
{
	std::vector<std::string> ids;
	const std::string pattern = directory + "/*";
	if ( directory.empty() || pattern.size() >= MAX_PATH )
		return ids;

	const std::string absDir = V_IsAbsolutePath( directory.c_str() ) ? directory :
		( CurrentGameDirectory().empty() ? directory : ( CurrentGameDirectory() + "/" + directory ) );

	FileFindHandle_t find = FILESYSTEM_INVALID_FIND_HANDLE;
	for ( const char *name = filesystem->FindFirstEx( pattern.c_str(), pathId, &find ); name;
		name = filesystem->FindNext( find ) )
	{
		if ( filesystem->FindIsDirectory( find ) )
		{
			if ( HL2SB_IsWorkshopAddonId( name ) )
			{
				const std::string fullItemDir = absDir + "/" + name;
				if ( HL2SB_IsBrokenSymlink( fullItemDir.c_str() ) )
				{
					if ( hl2sb_dev_msgs.GetBool() )
						Warning( "[HL2SB] workshop: '%s' is a broken symlink/junction (target missing) - skipping\n",
							fullItemDir.c_str() );
					continue;
				}
				ids.push_back( name );
			}
		}
		else if ( includeFlatArchives )
		{
			const std::string id = WorkshopIdFromFileName( name );
			if ( !id.empty() )
				ids.push_back( id );
		}
	}
	if ( find != FILESYSTEM_INVALID_FIND_HANDLE )
		filesystem->FindClose( find );

	std::sort( ids.begin(), ids.end() );
	ids.erase( std::unique( ids.begin(), ids.end() ), ids.end() );
	return ids;
}

bool HL2SB_IsWorkshopAddonDirectory( const char *name )
{
	if ( !filesystem || !HL2SB_IsWorkshopAddonId( name ) )
		return false;

	CUtlVector< CUtlString > archives;
	CollectWorkshopAddonGmas( name, archives );
	for ( const WorkshopContentRoot &root : LocalWorkshopRoots( CurrentGameDirectory() ) )
	{
		if ( !archives.IsEmpty() )
			break;
		CollectExternalWorkshopGmas( root, name, archives );
	}
	return !archives.IsEmpty();
}

void HL2SB_UnmountWorkshopAddon( const char *name )
{
	if ( !filesystem || !HL2SB_IsWorkshopAddonId( name ) )
		return;

	// The archive can still be mounted after its link has been removed from disk.
	const std::vector<MountedWorkshopArchive> gameArchives = GetMountedWorkshopArchives();
	const std::vector<MountedWorkshopArchive> modArchives = GetMountedWorkshopArchives( "MOD" );
	for ( const MountedWorkshopArchive &archive : gameArchives )
	{
		if ( archive.id != name )
			continue;
		filesystem->RemoveSearchPath( archive.path.c_str(), name );
		filesystem->RemoveSearchPath( archive.path.c_str(), "GAME" );
	}
	for ( const MountedWorkshopArchive &archive : modArchives )
	{
		if ( archive.id == name )
			filesystem->RemoveSearchPath( archive.path.c_str(), "MOD" );
	}
}

void HL2SB_MountGMAAddons( bool bReportWorkshop )
{
	if ( !filesystem )
		return;

	CUtlVector< CUtlString > archives;
	if ( !CommandLine()->HasParm( "-noaddons" ) )
		CollectGmas( "addons", archives, true );
	std::set<std::string> workshopIds;
	const bool bWorkshop = !CommandLine()->HasParm( "-noworkshop" );
	if ( bWorkshop )
	{
		std::set<std::string> selectedIds;
		for ( int i = 0; i < archives.Count(); ++i )
		{
			const std::string id = WorkshopIdFromFileName( V_UnqualifiedFileName( archives[i].String() ) );
			if ( !id.empty() )
				selectedIds.insert( id );
		}

		for ( const std::string &id : FindWorkshopIds( "addons", "MOD" ) )
		{
			if ( selectedIds.count( id ) || HL2SB_IsWorkshopAddonDisabled( id.c_str() ) )
				continue;
			const int previousCount = archives.Count();
			CollectWorkshopAddonGmas( id.c_str(), archives );
			if ( archives.Count() != previousCount )
				selectedIds.insert( id );
		}

		for ( const WorkshopContentRoot &root : LocalWorkshopRoots( CurrentGameDirectory() ) )
		{
			for ( const std::string &id : FindWorkshopIds( root.absolute, NULL, true ) )
			{
				// Count subscriptions before filtering disabled items or duplicate roots.
				if ( bReportWorkshop )
					workshopIds.insert( id );
				if ( selectedIds.count( id ) || HL2SB_IsWorkshopAddonDisabled( id.c_str() ) )
					continue;
				const int previousCount = archives.Count();
				CollectExternalWorkshopGmas( root, id, archives );
				if ( archives.Count() != previousCount )
					selectedIds.insert( id );
			}
		}
	}

	// The verification signal: this line must appear exactly once per realm.
	if ( hl2sb_dev_msgs.GetBool() )
	Msg( "[HL2SB] GMA: found %d archive(s) for mounting\n", archives.Count() );

	// Sort so the mount order (and therefore search-path precedence between
	// two archives shipping the same file) is deterministic.
	for ( int i = 1; i < archives.Count(); ++i )
	{
		for ( int j = i; j > 0 && V_stricmp( archives[ j - 1 ].String(), archives[ j ].String() ) > 0; --j )
		{
			CUtlString tmp = archives[ j - 1 ];
			archives[ j - 1 ] = archives[ j ];
			archives[ j ] = tmp;
		}
	}

	int64 nTotalBytes = 0;

	for ( int i = 0; i < archives.Count(); ++i )
	{
		const char *szArchiveRelative = archives[i].String();

		nTotalBytes += (int64)filesystem->Size( szArchiveRelative, "MOD" );

		// Idempotent: an archive already mounted on a path ID is skipped by the
		// filesystem, so re-enabling an addon can just call this again.
		filesystem->AddSearchPath( szArchiveRelative, "MOD", PATH_ADD_TO_TAIL );
		filesystem->AddSearchPath( szArchiveRelative, "GAME", PATH_ADD_TO_TAIL );
	}

	// Verify actual GAME mounts. Multiple packs for the same item count once.
	const int nWorkshopTotal = (int)workshopIds.size();
	// engine.GetAddons exposes these IDs as titles for stock file.Find calls.
	for ( const MountedWorkshopArchive &archive : GetMountedWorkshopArchives() )
	{
		workshopIds.erase( archive.id );
		filesystem->MarkPathIDByRequestOnly( archive.id.c_str(), true );
		filesystem->AddSearchPath( archive.path.c_str(), archive.id.c_str(), PATH_ADD_TO_TAIL );
	}

	if ( bReportWorkshop && bWorkshop )
		Msg( "Mounted %i of %i workshop addons!\n", nWorkshopTotal - (int)workshopIds.size(), nWorkshopTotal );

	if ( hl2sb_dev_msgs.GetBool() )
	Msg( "[HL2SB] GMA: total %d archive(s), %.1f MB\n",
		archives.Count(), (double)nTotalBytes / ( 1024.0 * 1024.0 ) );
}

static std::vector<MountedWorkshopArchive> GetMountedWorkshopArchives( const char *pathId )
{
	std::vector<MountedWorkshopArchive> archives;
	const std::string gameDirectory = CurrentGameDirectory();
	const std::vector<WorkshopContentRoot> roots = LocalWorkshopRoots( gameDirectory );
	const int size = filesystem->GetSearchPath( pathId, true, NULL, 0 );
	if ( size <= 0 )
		return archives;
	std::vector<char> paths( size );
	filesystem->GetSearchPath( pathId, true, paths.data(), size );
	for ( const char *start = paths.data(); *start; )
	{
		const char *end = strchr( start, ';' );
		if ( !end )
			end = start + strlen( start );
		std::string path( start, end );
		start = *end ? end + 1 : end;
		for ( size_t i = 0; i < path.size(); ++i )
		{
			if ( path[i] == '\\' )
				path[i] = '/';
		}
		if ( !path.empty() && path.back() == '/' )
			path.pop_back();
		if ( !IsGmaName( path.c_str() ) )
			continue;

		size_t fileStart;
		const std::string id = WorkshopIdForPath( path, gameDirectory, roots, fileStart );
		if ( !id.empty() )
			archives.push_back( { path, id, fileStart } );
	}
	return archives;
}

static std::string OPGM_ResolveGMA( const char *name, size_t length )
{
	if ( !filesystem || !length || length >= MAX_PATH || strlen( name ) != length ||
		!IsGmaName( name ) || strpbrk( name, ":;*?\"\r\n" ) || strstr( name, ".." ) ||
		V_IsAbsolutePath( name ) || *name == '/' || *name == '\\' )
		return {};

	char relative[MAX_PATH];
	V_strncpy( relative, name, sizeof( relative ) );
	V_FixSlashes( relative, '/' );
	for ( const MountedWorkshopArchive &archive : GetMountedWorkshopArchives() )
	{
		if ( !V_stricmp( archive.path.c_str() + archive.fileStart, relative ) )
			return archive.path;
	}
	char path[MAX_PATH];
	if ( !filesystem->RelativePathToFullPath( relative, "GAME", path, sizeof( path ), FILTER_CULLPACK ) )
		return {};
	return path;
}

int OPGM_GameMountGMA( lua_State *L )
{
	size_t length = 0;
	const char *name = luaL_checklstring( L, 1, &length );
	const std::string path = OPGM_ResolveGMA( name, length );
	if ( path.empty() || V_stristr( path.c_str(), ".vpk" ) || V_stristr( path.c_str(), ".bsp" ) ||
		!HL2SB_IsValidGMAArchive( path.c_str() ) )
	{
		lua_pushboolean( L, false );
		return 1;
	}

	// Keep one reference while promoting an existing archive. Enumerate only
	// this archive, including entries shadowed by other mounted addons.
	const char *id = "OPGM_MOUNTGMA";
	filesystem->AddSearchPath( path.c_str(), id, PATH_ADD_TO_HEAD );
	std::vector<std::string> pending( 1 ), files;
	while ( !pending.empty() )
	{
		const std::string dir = pending.back();
		pending.pop_back();
		FileFindHandle_t handle = FILESYSTEM_INVALID_FIND_HANDLE;
		for ( const char *entry = filesystem->FindFirstEx( ( dir + "*" ).c_str(), id, &handle );
			entry; entry = filesystem->FindNext( handle ) )
		{
			if ( !filesystem->FindIsDirectory( handle ) )
				files.push_back( dir + entry );
			else if ( strcmp( entry, "." ) && strcmp( entry, ".." ) && dir.size() + strlen( entry ) + 2 < MAX_PATH )
				pending.push_back( dir + entry + "/" );
		}
		if ( handle != FILESYSTEM_INVALID_FIND_HANDLE )
			filesystem->FindClose( handle );
	}
	if ( !files.empty() )
	{
		for ( const char *target : { "MOD", "GAME" } )
		{
			filesystem->RemoveSearchPath( path.c_str(), target );
			filesystem->AddSearchPath( path.c_str(), target, PATH_ADD_TO_HEAD );
		}
	}
	filesystem->RemoveSearchPath( path.c_str(), id );
	lua_pushboolean( L, !files.empty() );
	if ( files.empty() )
		return 1;
	lua_createtable( L, (int)files.size(), 0 );
	int index = 1;
	for ( const std::string &file : files )
	{
		lua_pushstring( L, file.c_str() );
		lua_rawseti( L, -2, index++ );
	}
	return 2;
}

void HL2SB_AppendMountedWorkshopAddons( lua_State *L, int firstIndex )
{
	std::vector<std::string> reportedIds;
	for ( const MountedWorkshopArchive &archive : GetMountedWorkshopArchives() )
	{
		const std::string &id = archive.id;
		if ( std::find( reportedIds.begin(), reportedIds.end(), id ) != reportedIds.end() )
			continue;

		reportedIds.push_back( id );
		const std::string file = archive.path.substr( archive.fileStart );
		lua_newtable( L );
		lua_pushstring( L, id.c_str() ); lua_setfield( L, -2, "wsid" );
		lua_pushstring( L, id.c_str() ); lua_setfield( L, -2, "title" );
		lua_pushstring( L, file.c_str() ); lua_setfield( L, -2, "file" );
		lua_pushliteral( L, "" ); lua_setfield( L, -2, "tags" );
		lua_pushboolean( L, true ); lua_setfield( L, -2, "mounted" );
		lua_pushboolean( L, true ); lua_setfield( L, -2, "downloaded" );
		const char *emptyFields[] = { "models", "timeadded", "updated", "size" };
		for ( size_t i = 0; i < ARRAYSIZE( emptyFields ); ++i )
		{
			lua_pushinteger( L, 0 );
			lua_setfield( L, -2, emptyFields[i] );
		}
		lua_rawseti( L, -2, firstIndex++ );
	}
}

static const int kGMAMetadataReadLimit = 32 * 1024;
static const int kGMAMetadataStringLimit = 4096;

static bool IsPlainGMAHeader( const void *header, int bytes )
{
	return bytes >= 5 && !memcmp( header, "GMAD", 4 ) &&
		static_cast<const unsigned char *>( header )[4] >= 1 &&
		static_cast<const unsigned char *>( header )[4] <= 3;
}

static bool ReadGMAHeaderString( const char *&cursor, const char *end, std::string *value = NULL )
{
	const char *terminator = static_cast<const char *>(
		memchr( cursor, '\0', std::min( static_cast<int>( end - cursor ), kGMAMetadataStringLimit ) ) );
	if ( !terminator )
		return false;
	if ( value )
		value->assign( cursor, terminator );
	cursor = terminator + 1;
	return true;
}

enum GMARequiredContentLayout
{
	GMA_NO_REQUIRED_CONTENT,
	GMA_REQUIRED_CONTENT_LIST,
	GMA_SINGLE_REQUIRED_CONTENT,
};

static bool StartsGMAFileIndex( const char *cursor, const char *end )
{
	if ( end - cursor < 4 )
		return false;
	if ( !memcmp( cursor, "\0\0\0\0", 4 ) )
		return end - cursor == 4 || end - cursor == 8; // Empty archive with optional CRC.
	if ( memcmp( cursor, "\1\0\0\0", 4 ) )
		return false;

	cursor += 4;
	const char *name = cursor;
	// The first entry needs a filename, size and CRC. A short probe is enough
	// to distinguish layouts without walking the potentially large index.
	return ReadGMAHeaderString( cursor, end ) && cursor > name + 1 &&
		end - cursor >= 12 && cursor - name <= 512;
}

static bool ReadGMAHeaderFields( const char *cursor, const char *end,
	GMARequiredContentLayout layout, HL2SBLocalGMAMetadata &metadata )
{
	if ( layout == GMA_REQUIRED_CONTENT_LIST )
	{
		const char *start;
		int count = 0;
		do
		{
			start = cursor;
			if ( ++count > 64 || !ReadGMAHeaderString( cursor, end ) )
				return false;
		}
		while ( cursor != start + 1 );
	}
	else if ( layout == GMA_SINGLE_REQUIRED_CONTENT && !ReadGMAHeaderString( cursor, end ) )
	{
		return false;
	}

	HL2SBLocalGMAMetadata fields;
	if ( !ReadGMAHeaderString( cursor, end, &fields.title ) ||
		!ReadGMAHeaderString( cursor, end, &fields.description ) ||
		!ReadGMAHeaderString( cursor, end, &fields.author ) || fields.title.empty() ||
		fields.title.find_first_of( "\r\n" ) != std::string::npos )
		return false;

	// The next field is an addon version on modern archives, followed by
	// the file index. Some old packers omitted the addon version.
	if ( ( end - cursor < 4 || !StartsGMAFileIndex( cursor + 4, end ) ) &&
		!StartsGMAFileIndex( cursor, end ) )
		return false;

	metadata = fields;
	return true;
}

// KeyValuesJSONParser is recursive. Metadata only needs a shallow object and
// tag list, so bound nesting before handing it data from untrusted archives.
static bool IsShallowGMAMetadataJSON( const std::string &json )
{
	const size_t first = json.find_first_not_of( " \t\r\n" );
	if ( first == std::string::npos || json[first] != '{' )
		return false;

	int depth = 0;
	char quote = '\0';
	for ( size_t index = first; index < json.size(); ++index )
	{
		const char character = json[index];
		if ( quote )
		{
			if ( character == '\\' )
				++index;
			else if ( character == quote )
				quote = '\0';
		}
		else if ( character == '"' || character == '\'' )
		{
			quote = character;
		}
		else if ( character == '{' || character == '[' )
		{
			if ( ++depth > 16 )
				return false;
		}
		else if ( character == '}' || character == ']' )
		{
			if ( --depth < 0 )
				return false;
		}
	}
	return depth == 0;
}

static void ReadGMADescription( HL2SBLocalGMAMetadata &metadata )
{
	if ( !IsShallowGMAMetadataJSON( metadata.description ) )
		return;

	KeyValuesJSONParser parser( metadata.description.c_str() );
	KeyValues *root = parser.ParseFile();
	if ( !root )
		return;

	metadata.description = root->GetString( "description", "" );
	metadata.type = root->GetString( "type", "" );
	KeyValues *tags = root->FindKey( "tags" );
	if ( tags && tags->GetDataType() == KeyValues::TYPE_STRING )
	{
		metadata.tags = tags->GetString();
	}
	else if ( tags )
	{
		for ( KeyValues *tag = tags->GetFirstValue(); tag; tag = tag->GetNextValue() )
		{
			if ( tag->GetDataType() != KeyValues::TYPE_STRING || !tag->GetString()[0] )
				continue;
			if ( !metadata.tags.empty() )
				metadata.tags += ", ";
			metadata.tags += tag->GetString();
		}
	}
	root->deleteThis();
}

static bool ParseGMAMetadata( const char *begin, int bytes, HL2SBLocalGMAMetadata &metadata )
{
	if ( !IsPlainGMAHeader( begin, bytes ) )
		return false;

	const int version = begin[4];
	const char *const end = begin + bytes;
	const int modernHeader = 5 + 8 + 8; // Magic, format version, Steam ID and timestamp.
	const GMARequiredContentLayout officialLayout =
		version > 1 ? GMA_REQUIRED_CONTENT_LIST : GMA_NO_REQUIRED_CONTENT;
	const bool official = bytes >= modernHeader &&
		ReadGMAHeaderFields( begin + modernHeader, end, officialLayout, metadata );
	if ( !official )
	{
		const bool alternate = version >= 3
			? bytes >= modernHeader &&
				ReadGMAHeaderFields( begin + modernHeader, end, GMA_SINGLE_REQUIRED_CONTENT, metadata )
			: ReadGMAHeaderFields( begin + 5, end, GMA_NO_REQUIRED_CONTENT, metadata ) ||
				ReadGMAHeaderFields( begin + 5, end, GMA_REQUIRED_CONTENT_LIST, metadata );
		if ( !alternate )
			return false;
	}
	ReadGMADescription( metadata );
	return true;
}

static bool ReadGMAMetadata( FileHandle_t file, unsigned int archiveSize, HL2SBLocalGMAMetadata &metadata )
{
	std::vector<char> header( std::min<unsigned int>( archiveSize, kGMAMetadataReadLimit ) );
	if ( header.size() < 5 )
		return false;

	filesystem->Seek( file, 0, FILESYSTEM_SEEK_HEAD );
	const int bytes = filesystem->Read( header.data(), static_cast<int>( header.size() ), file );
	return ParseGMAMetadata( header.data(), bytes, metadata );
}

static bool ReadLegacyGMAMetadata( FileHandle_t file, unsigned int archiveSize, unsigned int uncompressedSize,
	const unsigned char *properties, HL2SBLocalGMAMetadata &metadata )
{
	if ( archiveSize <= kLegacyBinHeaderSize )
		return false;

	const unsigned int streamSize = archiveSize - kLegacyBinHeaderSize + kLegacyBinPrefixSize;
	std::vector<unsigned char> input( std::min<unsigned int>( streamSize, kLegacyBinBufferSize ) );
	input[2] = 5; // ZIP-LZMA format prefix used by the engine's streaming decoder.
	memcpy( input.data() + 4, properties, 5 );

	// A prefix cannot refer to history before its beginning. A small
	// dictionary suffices and bounds the memory allocated by the decoder.
	const uint32 dictionary = (uint32)properties[1] | ( (uint32)properties[2] << 8 ) |
		( (uint32)properties[3] << 16 ) | ( (uint32)properties[4] << 24 );
	if ( dictionary > kGMAMetadataReadLimit )
	{
		for ( int i = 0; i < 4; ++i )
			input[5 + i] = ( kGMAMetadataReadLimit >> ( 8 * i ) ) & 0xFF;
	}

	const int read = filesystem->Read( input.data() + kLegacyBinPrefixSize,
		static_cast<int>( input.size() ) - kLegacyBinPrefixSize, file );
	if ( read <= 0 )
		return false;
	std::vector<unsigned char> output( std::min<unsigned int>( uncompressedSize, kGMAMetadataReadLimit ) );
	CLZMAStream stream;
	stream.InitZIPHeader( streamSize, uncompressedSize );
	unsigned int consumed, produced;
	return stream.Read( input.data(), read + kLegacyBinPrefixSize, output.data(),
		static_cast<unsigned int>( output.size() ), consumed, produced ) &&
		ParseGMAMetadata( reinterpret_cast<const char *>( output.data() ), produced, metadata );
}

bool HL2SB_IsValidGMAArchive( const char *absolutePath )
{
	if ( !filesystem || !absolutePath || !absolutePath[0] )
		return false;

	FileHandle_t file = filesystem->Open( absolutePath, "rb" );
	if ( file == FILESYSTEM_INVALID_HANDLE )
		return false;

	const unsigned int archiveSize = filesystem->Size( file );
	unsigned char header[5] = {};
	const int bytes = filesystem->Read( header, sizeof( header ), file );
	filesystem->Close( file );
	return archiveSize >= 22 && IsPlainGMAHeader( header, bytes );
}

bool HL2SB_IsValidLegacyBinArchive( const char *absolutePath )
{
	if ( !filesystem || !absolutePath || !absolutePath[0] )
		return false;

	FileHandle_t file = filesystem->Open( absolutePath, "rb" );
	if ( file == FILESYSTEM_INVALID_HANDLE )
		return false;

	const unsigned int archiveSize = filesystem->Size( file );
	unsigned char header[kLegacyBinHeaderSize] = {};
	const int bytes = filesystem->Read( header, sizeof( header ), file );
	filesystem->Close( file );

	unsigned char properties[5] = { 0, 0, 0, 0, 0 };
	uint64 nUncompressedSize = 0;
	return archiveSize > kLegacyBinHeaderSize &&
		ParseLegacyBinHeader( header, bytes, properties, &nUncompressedSize );
}

bool HL2SB_ReadLocalGMAMetadata( const char *absolutePath, HL2SBLocalGMAMetadata &metadata )
{
	metadata = HL2SBLocalGMAMetadata();
	if ( !filesystem || !absolutePath || !V_IsAbsolutePath( absolutePath ) )
		return false;

	FileHandle_t file = filesystem->Open( absolutePath, "rb" );
	if ( file == FILESYSTEM_INVALID_HANDLE )
		return false;

	const unsigned int archiveSize = filesystem->Size( file );
	bool result = false;
	unsigned char header[kLegacyBinHeaderSize];
	const int bytes = filesystem->Read( header, sizeof( header ), file );
	if ( archiveSize >= 22 && IsPlainGMAHeader( header, bytes ) )
	{
		filesystem->Seek( file, 0, FILESYSTEM_SEEK_HEAD );
		result = ReadGMAMetadata( file, archiveSize, metadata );
	}
	else if ( IsLegacyBinName( absolutePath ) )
	{
		unsigned char properties[5] = { 0, 0, 0, 0, 0 };
		uint64 nUncompressedSize = 0;
		if ( ParseLegacyBinHeader( header, bytes, properties, &nUncompressedSize ) )
			result = ReadLegacyGMAMetadata( file, archiveSize, static_cast<unsigned int>( nUncompressedSize ), properties, metadata );
	}
	filesystem->Close( file );
	return result;
}

struct LocalWorkshopItem
{
	uint64 size;
	time_t updated;
	std::string file;
	HL2SBLocalGMAMetadata metadata;
};

static bool ReadWorkshopArchive( const std::string &archive, size_t fileStart, LocalWorkshopItem *item,
	const std::string &cacheArchive )
{
	if ( archive.size() >= MAX_PATH )
		return false;

	FileHandle_t file = filesystem->Open( archive.c_str(), "rb" );
	if ( file == FILESYSTEM_INVALID_HANDLE )
		return false;

	unsigned char header[kLegacyBinHeaderSize];
	const int bytes = filesystem->Read( header, sizeof( header ), file );
	const unsigned int archiveSize = filesystem->Size( file );

	unsigned char properties[5] = { 0, 0, 0, 0, 0 };
	uint64 nUncompressedSize = 0;
	const bool plain = archiveSize >= 22 && IsPlainGMAHeader( header, bytes );
	const bool legacy = !plain && IsLegacyBinName( archive.c_str() ) &&
		ParseLegacyBinHeader( header, bytes, properties, &nUncompressedSize );

	if ( item && ( plain || legacy ) )
	{
		if ( item->file.empty() )
			item->file = archive.substr( fileStart );
		item->size += archiveSize;
		const time_t updated = filesystem->GetFileTime( archive.c_str() );
		if ( updated > item->updated )
			item->updated = updated;

		if ( !cacheArchive.empty() && item->metadata.title.empty() )
		{
			if ( plain )
				ReadGMAMetadata( file, archiveSize, item->metadata );
			else
			{
				const bool cached = filesystem->GetFileTime( cacheArchive.c_str() ) >= updated &&
					IsExtractedWorkshopArchive( cacheArchive.c_str(), nUncompressedSize ) &&
					HL2SB_ReadLocalGMAMetadata( cacheArchive.c_str(), item->metadata );
				if ( !cached )
					ReadLegacyGMAMetadata( file, archiveSize, static_cast<unsigned int>( nUncompressedSize ),
						properties, item->metadata );
			}
		}
	}
	filesystem->Close( file );
	return plain || legacy;
}

static bool ReadWorkshopItem( const WorkshopContentRoot &root, const std::string &id, LocalWorkshopItem *item,
	const std::string &cacheArchive = std::string() )
{
	const size_t fileStart = root.absolute.size() - root.relative.size();
	const std::string directory = root.absolute + "/" + id;
	const std::string pattern = directory + "/*";
	if ( pattern.size() >= MAX_PATH )
		return false;

	FileFindHandle_t find = FILESYSTEM_INVALID_FIND_HANDLE;
	bool hasArchive = false;
	for ( const char *name = filesystem->FindFirst( pattern.c_str(), &find ); name; name = filesystem->FindNext( find ) )
	{
		if ( name[0] == '.' || filesystem->FindIsDirectory( find ) || ( !IsGmaName( name ) && !IsLegacyBinName( name ) ) )
			continue;

		if ( ReadWorkshopArchive( directory + "/" + name, fileStart, item, cacheArchive ) )
		{
			hasArchive = true;
			if ( !item )
				break;
		}
	}
	if ( find != FILESYSTEM_INVALID_FIND_HANDLE )
		filesystem->FindClose( find );

	if ( hasArchive )
		return true;
	const std::string flatArchive = FindFlatWorkshopArchive( root.absolute, id );
	return !flatArchive.empty() && ReadWorkshopArchive( flatArchive, fileStart, item, cacheArchive );
}

bool HL2SB_ReadWorkshopMetadata( const char *gameDirectory, const char *id, HL2SBLocalGMAMetadata &metadata )
{
	if ( !filesystem || !HL2SB_IsWorkshopAddonId( id ) )
		return false;
	const std::string directory = NormalizeGameDirectory( gameDirectory );
	for ( const WorkshopContentRoot &root : LocalWorkshopRoots( directory ) )
	{
		LocalWorkshopItem item = {};
		if ( ReadWorkshopItem( root, id, &item, WorkshopCacheArchivePath( directory, id ) ) )
		{
			metadata = item.metadata;
			return true;
		}
	}
	return false;
}

bool HL2SB_HasLocalWorkshopContent( const char *gameDirectory, const char *id )
{
	if ( !filesystem || !HL2SB_IsWorkshopAddonId( id ) )
		return false;
	for ( const WorkshopContentRoot &root : LocalWorkshopRoots( NormalizeGameDirectory( gameDirectory ) ) )
	{
		if ( ReadWorkshopItem( root, id, NULL ) )
			return true;
	}
	return false;
}

void HL2SB_PushLocalWorkshopContent( lua_State *L, const char *gameDirectory, bool includeMetadata )
{
	lua_newtable( L );
	if ( !filesystem )
		return;

	std::set<std::string> reportedIds, mountedIds;
	for ( const MountedWorkshopArchive &archive : GetMountedWorkshopArchives() )
		mountedIds.insert( archive.id );
	const std::string normalizedGameDirectory = NormalizeGameDirectory( gameDirectory );
	int index = 1;
	for ( const WorkshopContentRoot &root : LocalWorkshopRoots( normalizedGameDirectory ) )
	{
		for ( const std::string &id : FindWorkshopIds( root.absolute, NULL, true ) )
		{
			LocalWorkshopItem item = {};
			const std::string cacheArchive = includeMetadata
				? WorkshopCacheArchivePath( normalizedGameDirectory, id.c_str() ) : std::string();
			if ( reportedIds.count( id ) || !ReadWorkshopItem( root, id, &item, cacheArchive ) )
				continue;
			reportedIds.insert( id );

			lua_newtable( L );
			lua_pushstring( L, id.c_str() ); lua_setfield( L, -2, "wsid" );
			const std::string &title = item.metadata.title.empty() ? id : item.metadata.title;
			lua_pushstring( L, title.c_str() ); lua_setfield( L, -2, "title" );
			lua_pushstring( L, item.metadata.tags.c_str() ); lua_setfield( L, -2, "tags" );
			if ( includeMetadata )
			{
				lua_pushstring( L, item.metadata.description.c_str() ); lua_setfield( L, -2, "description" );
				lua_pushstring( L, item.metadata.type.c_str() ); lua_setfield( L, -2, "type" );
				lua_pushstring( L, item.metadata.author.c_str() ); lua_setfield( L, -2, "author" );
			}
			lua_pushinteger( L, item.size ); lua_setfield( L, -2, "size" );
			lua_pushinteger( L, item.updated ); lua_setfield( L, -2, "updated" );
			lua_pushinteger( L, item.updated ); lua_setfield( L, -2, "timeadded" );
			lua_pushboolean( L, mountedIds.count( id ) != 0 ); lua_setfield( L, -2, "mounted" );
			lua_pushboolean( L, true ); lua_setfield( L, -2, "downloaded" );
			lua_pushboolean( L, true ); lua_setfield( L, -2, "local_workshop" );
			lua_pushboolean( L, true ); lua_setfield( L, -2, "installed" );
			lua_pushstring( L, item.file.c_str() ); lua_setfield( L, -2, "file" );
			lua_rawseti( L, -2, index++ );
		}
	}
}
