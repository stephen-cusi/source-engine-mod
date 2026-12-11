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
#include <map>
#include <string>
#include <vector>
#include <set>

#include "hl2sb_gma.h"

// memdbgon must be the last include file in a .cpp file!!!
extern ConVar hl2sb_dev_msgs;

#include "tier0/memdbgon.h"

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
	if ( rename( szTemporary, pszDestination ) != 0 )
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

	FileFindHandle_t find = FILESYSTEM_INVALID_FIND_HANDLE;
	for ( const char *name = filesystem->FindFirstEx( pattern.c_str(), pathId, &find ); name;
		name = filesystem->FindNext( find ) )
	{
		if ( filesystem->FindIsDirectory( find ) )
		{
			if ( HL2SB_IsWorkshopAddonId( name ) )
				ids.push_back( name );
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

void HL2SB_MountGMAAddons()
{
	if ( !filesystem )
		return;

	CUtlVector< CUtlString > archives;
	if ( !CommandLine()->HasParm( "-noaddons" ) )
		CollectGmas( "addons", archives, true );
	if ( CommandLine()->FindParm( "-noworkshop" ) == 0 )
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

	// engine.GetAddons exposes these IDs as titles for stock file.Find calls.
	for ( const MountedWorkshopArchive &archive : GetMountedWorkshopArchives() )
	{
		filesystem->MarkPathIDByRequestOnly( archive.id.c_str(), true );
		filesystem->AddSearchPath( archive.path.c_str(), archive.id.c_str(), PATH_ADD_TO_TAIL );
	}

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

		// Resolves <gamedir>/addons/<id>/*.gma, <gamedir>/cache/workshop/<id>.gma
		// and both external Workshop layouts through the same code the disabled
		// addon check uses.
		size_t fileStart;
		const std::string id = WorkshopIdForPath( path, gameDirectory, roots, fileStart );
		if ( !id.empty() )
			archives.push_back( { path, id, fileStart } );
	}
	return archives;
}

// Metadata is untrusted archive input. Validate the complete index before using a
// candidate header layout, and cache both successes and failures by file state.
struct GmaMetadata
{
	bool valid = false;
	bool headerValid = false;
	unsigned int size = 0;
	time_t modified = 0;
	std::string title, description, author;
};

static bool GmaRead( FileHandle_t file, void *out, int bytes )
{
	return filesystem->Read( out, bytes, file ) == bytes;
}

static bool GmaInteger( FileHandle_t file, int bytes, uint64 &value )
{
	unsigned char data[8];
	if ( !GmaRead( file, data, bytes ) ) return false;
	value = 0;
	for ( int i = bytes - 1; i >= 0; --i ) value = ( value << 8 ) | data[i];
	return true;
}

static bool GmaString( FileHandle_t file, std::string &value, size_t limit = 4096 )
{
	value.clear();
	for ( size_t i = 0; i < limit; ++i )
	{
		unsigned char c;
		if ( !GmaRead( file, &c, 1 ) ) return false;
		if ( !c ) return true;
		value += static_cast<char>( c );
	}
	return false;
}

static bool GmaMetadataVariant( FileHandle_t file, unsigned int size, int requiredMode,
	int versionMode, GmaMetadata &result, bool &suspicious )
{
	filesystem->Seek( file, 0, FILESYSTEM_SEEK_HEAD );
	unsigned char header[5];
	if ( !GmaRead( file, header, 5 ) || memcmp( header, "GMAD", 4 ) || header[4] < 1 || header[4] > 3 ) return false;
	uint64 value;
	if ( header[4] >= 3 && ( !GmaInteger( file, 8, value ) || !GmaInteger( file, 8, value ) ) ) return false;
	std::string text;
	suspicious = false;
	for ( int i = 0; i < ( requiredMode ? 1 : 64 ); ++i )
	{
		if ( !GmaString( file, text ) ) return false;
		if ( text.empty() ) break;
		if ( text.find_first_of( "/\\\\." ) == std::string::npos ) suspicious = true;
		if ( !requiredMode && i == 63 ) return false;
	}
	if ( !GmaString( file, result.title ) || !GmaString( file, result.description ) || !GmaString( file, result.author ) ) return false;
	if ( ( versionMode == 1 || ( versionMode == 2 && header[4] >= 3 ) ) && !GmaInteger( file, 4, value ) ) return false;
	uint64 total = 0;
	for ( int count = 0; count <= 256 * 1024; ++count )
	{
		if ( !GmaInteger( file, 4, value ) ) return false;
		if ( value == 0 )
		{
			const unsigned int offset = filesystem->Tell( file );
			return count > 0 && offset <= size && total <= size - offset;
		}
		if ( count == 256 * 1024 || !GmaString( file, text, 512 ) || text.empty() ||
			!GmaInteger( file, 8, value ) || value >= 0xFFFFFFF0ull || value > size || total > size - value ) return false;
		// Match the mount parser's first-entry sanity check so malformed headers
		// cannot be mistaken for another layout merely because an index fits.
		if ( count == 0 )
			for ( unsigned char c : text )
				if ( c < 32 || c == 127 ) return false;
		total += value;
		if ( !GmaInteger( file, 4, value ) ) return false;
	}
	return false;
}

static GmaMetadata ReadGmaMetadata( const std::string &path )
{
	static std::map<std::string, GmaMetadata> cache;
	GmaMetadata result;
	result.size = filesystem->Size( path.c_str() );
	result.modified = filesystem->GetFileTime( path.c_str() );
	auto found = cache.find( path );
	if ( found != cache.end() && found->second.size == result.size && found->second.modified == result.modified ) return found->second;
	FileHandle_t file = filesystem->Open( path.c_str(), "rb" );
	if ( file == FILESYSTEM_INVALID_HANDLE ) return result;
	{
		unsigned char header[5];
		result.headerValid = result.size >= 22 && GmaRead( file, header, 5 ) &&
			!memcmp( header, "GMAD", 4 ) && header[4] >= 1 && header[4] <= 3;
		if ( result.headerValid )
		{
			const int variants[][2] = { {0,2}, {1,2}, {0,0}, {1,0}, {0,1}, {1,1} };
			GmaMetadata fallback = result;
			bool hasFallback = false;
			for ( size_t i = 0; i < ARRAYSIZE( variants ); ++i )
			{
				GmaMetadata candidate = result;
				bool suspicious;
				if ( !GmaMetadataVariant( file, result.size, variants[i][0], variants[i][1], candidate, suspicious ) ) continue;
				candidate.valid = true;
				if ( !suspicious ) { result = candidate; break; }
				if ( !hasFallback ) { fallback = candidate; hasFallback = true; }
			}
			if ( !result.valid && hasFallback ) result = fallback;
		}
		filesystem->Close( file );
	}
	// Keep previously cached archives stable when the catalog exceeds the cap.
	// Clearing the entire cache here makes large catalogs reparse every archive
	// on every refresh; uncached overflow entries are safer than a cache storm.
	if ( found != cache.end() )
		found->second = result;
	else if ( cache.size() < 16384 )
		cache[path] = result;
	return result;
}

static void PushGmaMetadata( lua_State *L, const GmaMetadata &metadata, const std::string &id )
{
	const std::string &title = metadata.valid && !metadata.title.empty() ? metadata.title : id;
	lua_pushlstring( L, title.data(), title.size() ); lua_setfield( L, -2, "title" );
	std::string description = metadata.description;
	// GMA v3 often stores addon.json in the description field. Expose its
	// human-readable description while preserving plain text from older packs.
	if ( !description.empty() && description[0] == '{' )
	{
		KeyValuesJSONParser parser( description.data(), static_cast<int>( description.size() ) );
		KeyValues *parsed = parser.ParseFile();
		KeyValues::AutoDelete release( parsed );
		if ( parsed )
		{
			const char *value = parsed->GetString( "description", parsed->GetString( "desc", "" ) );
			description = value;
		}
	}
	lua_pushlstring( L, description.data(), description.size() ); lua_setfield( L, -2, "description" );
	lua_pushlstring( L, metadata.author.data(), metadata.author.size() ); lua_setfield( L, -2, "author" );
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
		const GmaMetadata metadata = ReadGmaMetadata( archive.path );
		PushGmaMetadata( L, metadata, id );
		lua_pushnumber( L, static_cast<lua_Number>( metadata.size ) ); lua_setfield( L, -2, "size" );
		lua_pushstring( L, file.c_str() ); lua_setfield( L, -2, "file" );
		lua_pushliteral( L, "" ); lua_setfield( L, -2, "tags" );
		lua_pushboolean( L, true ); lua_setfield( L, -2, "mounted" );
		lua_pushboolean( L, true ); lua_setfield( L, -2, "downloaded" );
		const char *emptyFields[] = { "models", "timeadded", "updated" };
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

bool HL2SB_ReadLocalGMAMetadata( const char *absolutePath, HL2SBLocalGMAMetadata &metadata )
{
	metadata = HL2SBLocalGMAMetadata();
	if ( !filesystem || !absolutePath || !V_IsAbsolutePath( absolutePath ) )
		return false;

	FileHandle_t file = filesystem->Open( absolutePath, "rb" );
	if ( file == FILESYSTEM_INVALID_HANDLE )
		return false;

	const bool result = ReadGMAMetadata( file, filesystem->Size( file ), metadata );
	filesystem->Close( file );
	return result;
}

struct LocalWorkshopItem
{
	uint64 size;
	time_t updated;
	std::string file;
	std::string metadataPath;
	GmaMetadata metadata;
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

	// Header sanity: a half-downloaded or unrelated file must not be reported as
	// installed content, and the metadata pass below re-validates the index.
	unsigned char properties[5] = { 0, 0, 0, 0, 0 };
	uint64 nUncompressedSize = 0;
	const bool plain = archiveSize >= 22 && IsPlainGMAHeader( header, bytes );
	const bool legacy = !plain && IsLegacyBinName( archive.c_str() ) &&
		ParseLegacyBinHeader( header, bytes, properties, &nUncompressedSize );

	// Existence-only callers stop here; the metadata parse is not free.
	if ( !item )
		return true;

	if ( item->file.empty() && archive.size() > fileStart )
		item->file = archive.substr( fileStart );
	item->size += archiveSize;

	GmaMetadata metadata = ReadGmaMetadata( archive );
	if ( !metadata.modified )
		metadata.modified = filesystem->GetFileTime( archive.c_str() );
	if ( metadata.valid && ( item->metadataPath.empty() || archive < item->metadataPath ) )
	{
		item->metadataPath = archive;
		item->metadata = metadata;
	}
	if ( metadata.modified > item->updated )
		item->updated = metadata.modified;
	return true;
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

	// Flat layout: <workshop root>/<id>.gma instead of <root>/<id>/<file>.gma.
	const std::string flatArchive = FindFlatWorkshopArchive( root.absolute, id );
	return !flatArchive.empty() && ReadWorkshopArchive( flatArchive, fileStart, item, cacheArchive );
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
			PushGmaMetadata( L, item.metadata, id );
			lua_pushliteral( L, "" ); lua_setfield( L, -2, "tags" );
			lua_pushnumber( L, static_cast<lua_Number>( item.size ) ); lua_setfield( L, -2, "size" );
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
