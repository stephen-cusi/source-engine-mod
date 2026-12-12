//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Discovery and loading of addons/<pack>/ shader sources.
//          See shaderapigl_shaderpack.h for the on-disk layout and contract.
//
//===========================================================================//

#include "shaderapigl_shaderpack.h"
#include "shaderapigl_defaultshaders.h"

#include "tier0/platform.h"
#include "tier0/icommandline.h"
#include "tier0/dbg.h"
#include "tier1/strtools.h"

#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <string>
#include <vector>

#ifdef PLATFORM_WINDOWS_PC
#include <direct.h>
#include <io.h>
#endif

// The pack the default programs are written into when no addon ships GLSL.
static const char *const s_defaultPackName = "shaderpack_default";

//-----------------------------------------------------------------------------
// Loaded state
//-----------------------------------------------------------------------------
struct GL46ShaderPackEntry_t
{
	std::string	m_Name;
	std::vector<char> m_Vertex;
	std::vector<char> m_Fragment;
};

static std::string s_PackName;
static std::string s_PackPath;
static std::vector<char> s_GlobalVertex;
static std::vector<char> s_GlobalFragment;
static std::vector<GL46ShaderPackEntry_t> s_Materials;
static bool s_bLoaded = false;
// Content stamp of the sources that are currently loaded.  Automatic reload
// compares a freshly computed stamp against this one, so a save is noticed even
// when the file size and the (second-resolution) timestamp happen to match.
static uint64 s_LoadedStamp = 0;
static uint64 s_LoadedStatStamp = 0;

//-----------------------------------------------------------------------------
// Small filesystem helpers.  shaderapigl does not link the game filesystem, so
// the pack loader talks to the OS directly and treats addons as plain folders.
//-----------------------------------------------------------------------------
static bool DirExists( const char *pPath )
{
#ifdef PLATFORM_WINDOWS_PC
	struct _finddata_t findData;
	const intptr_t handle = _findfirst( pPath, &findData );
	if ( handle == -1 )
		return false;
	const bool isDirectory = ( findData.attrib & _A_SUBDIR ) != 0;
	_findclose( handle );
	return isDirectory;
#else
	return false;
#endif
}

static bool FileExists( const char *pPath )
{
#ifdef PLATFORM_WINDOWS_PC
	struct _finddata_t findData;
	const intptr_t handle = _findfirst( pPath, &findData );
	if ( handle == -1 )
		return false;
	_findclose( handle );
	return ( findData.attrib & _A_SUBDIR ) == 0;
#else
	return false;
#endif
}

// Reads a whole text file and appends a NUL so it can be handed to glShaderSource
// as a C string.  Rejects empty files.
static bool ReadTextFile( const char *pPath, std::vector<char> &out )
{
	out.clear();
	FILE *pFile = fopen( pPath, "rb" );
	if ( !pFile )
		return false;
	if ( fseek( pFile, 0, SEEK_END ) != 0 )
	{
		fclose( pFile );
		return false;
	}
	const long size = ftell( pFile );
	if ( size <= 0 || size > ( 4 * 1024 * 1024 ) )
	{
		fclose( pFile );
		return false;
	}
	rewind( pFile );
	out.resize( (size_t)size + 1 );
	const size_t read = fread( out.data(), 1, (size_t)size, pFile );
	fclose( pFile );
	if ( read != (size_t)size )
	{
		out.clear();
		return false;
	}
	out[(size_t)size] = '\0';
	return true;
}

static void ListSubdirectories( const char *pDirectory, std::vector<std::string> &out )
{
#ifdef PLATFORM_WINDOWS_PC
	char pattern[MAX_PATH];
	V_snprintf( pattern, sizeof( pattern ), "%s\\*", pDirectory );
	struct _finddata_t findData;
	intptr_t handle = _findfirst( pattern, &findData );
	if ( handle == -1 )
		return;
	do
	{
		if ( ( findData.attrib & _A_SUBDIR ) && findData.name[0] != '.' )
			out.push_back( findData.name );
	}
	while ( _findnext( handle, &findData ) == 0 );
	_findclose( handle );
#endif
}

// Lists every *.vert / *.frag under one directory as full paths.
static void ListSourceFiles( const char *pDirectory, std::vector<std::string> &out )
{
#ifdef PLATFORM_WINDOWS_PC
	const char *extensions[2] = { "vert", "frag" };
	for ( int extension = 0; extension < 2; ++extension )
	{
		char pattern[MAX_PATH];
		V_snprintf( pattern, sizeof( pattern ), "%s\\*.%s", pDirectory, extensions[extension] );
		struct _finddata_t findData;
		intptr_t handle = _findfirst( pattern, &findData );
		if ( handle == -1 )
			continue;
		do
		{
			if ( findData.attrib & _A_SUBDIR )
				continue;
			char path[MAX_PATH];
			V_snprintf( path, sizeof( path ), "%s\\%s", pDirectory, findData.name );
			out.push_back( path );
		}
		while ( _findnext( handle, &findData ) == 0 );
		_findclose( handle );
	}
#endif
}

// FNV-1a over every source file's bytes, in a stable order, so any edit changes
// the stamp.  Content is hashed rather than mtime/size because editors may save
// twice within the timestamp resolution without changing the length.
static uint64 ComputeContentStamp( const std::string &packPath )
{
	if ( packPath.empty() )
		return 0;
	std::vector<std::string> files;
	char directory[MAX_PATH];
	V_snprintf( directory, sizeof( directory ), "%s\\shaders", packPath.c_str() );
	ListSourceFiles( directory, files );
	ListSourceFiles( packPath.c_str(), files );
	// _findfirst order is not defined; sort so the same content always hashes
	// the same way.
	for ( size_t i = 0; i + 1 < files.size(); ++i )
		for ( size_t j = 0; j + 1 < files.size() - i; ++j )
			if ( files[j] > files[j + 1] )
				std::swap( files[j], files[j + 1] );

	uint64 hash = 1469598103934665603ull;
	for ( size_t i = 0; i < files.size(); ++i )
	{
		std::vector<char> content;
		if ( !ReadTextFile( files[i].c_str(), content ) )
			continue;
		for ( size_t c = 0; c < files[i].size(); ++c )
		{
			hash ^= (unsigned char)files[i][c];
			hash *= 1099511628211ull;
		}
		for ( size_t c = 0; c + 1 < content.size(); ++c )
		{
			hash ^= (unsigned char)content[c];
			hash *= 1099511628211ull;
		}
	}
	// Distinguish "no files at all" from an empty hash.
	hash ^= (uint64)files.size();
	hash *= 1099511628211ull;
#ifdef PACK_STAMP_DEBUG
	fprintf( stderr, "[stamp] files=%u hash=%llx\n", (unsigned)files.size(), (unsigned long long)hash );
#endif
	return hash;
}

// Cheap first-pass signature: one directory scan per folder, no file contents.
// A pack that mirrors the built-in program under many material names can hold
// hundreds of files, and reading all of them twice a second is wasteful when
// nothing changed.  Content is still hashed whenever this signature moves, so a
// touch without an edit does not trigger a recompile.
static uint64 ComputeStatStamp( const std::string &packPath )
{
	if ( packPath.empty() )
		return 0;
	std::vector<std::string> entries;
	const char *directories[2] = { NULL, packPath.c_str() };
	char shaderDirectory[MAX_PATH];
	V_snprintf( shaderDirectory, sizeof( shaderDirectory ), "%s\\shaders", packPath.c_str() );
	if ( DirExists( shaderDirectory ) )
		directories[0] = shaderDirectory;

#ifdef PLATFORM_WINDOWS_PC
	for ( int directoryIndex = 0; directoryIndex < 2; ++directoryIndex )
	{
		const char *pDirectory = directories[directoryIndex];
		if ( !pDirectory )
			continue;
		const char *extensions[2] = { "vert", "frag" };
		for ( int extension = 0; extension < 2; ++extension )
		{
			char pattern[MAX_PATH];
			V_snprintf( pattern, sizeof( pattern ), "%s\\*.%s", pDirectory, extensions[extension] );
			struct _finddata_t findData;
			intptr_t handle = _findfirst( pattern, &findData );
			if ( handle == -1 )
				continue;
			do
			{
				if ( findData.attrib & _A_SUBDIR )
					continue;
				char line[MAX_PATH + 32];
				V_snprintf( line, sizeof( line ), "%s|%ld|%ld", findData.name, (long)findData.size,
							(long)findData.time_write );
				entries.push_back( line );
			}
			while ( _findnext( handle, &findData ) == 0 );
			_findclose( handle );
		}
	}
#endif

	for ( size_t i = 0; i + 1 < entries.size(); ++i )
		for ( size_t j = 0; j + 1 < entries.size() - i; ++j )
			if ( entries[j] > entries[j + 1] )
				std::swap( entries[j], entries[j + 1] );

	uint64 hash = 1469598103934665603ull;
	for ( size_t i = 0; i < entries.size(); ++i )
	{
		for ( size_t c = 0; c < entries[i].size(); ++c )
		{
			hash ^= (unsigned char)entries[i][c];
			hash *= 1099511628211ull;
		}
	}
	hash ^= (uint64)entries.size();
	hash *= 1099511628211ull;
	return hash;
}

//-----------------------------------------------------------------------------
// Candidate game roots, most specific first:
//   1. -game <dir>           (the mod folder the engine was launched with)
//   2. <cwd>/hl2sb           (default mod name, useful when only the base dir
//                             is the working directory)
//   3. <cwd>
//   4. <exe>/../hl2sb
//   5. <exe>/..
//-----------------------------------------------------------------------------
static void AppendPath( char *pOut, size_t outSize, const char *pBase, const char *pChild )
{
	if ( pChild && pChild[0] )
		V_snprintf( pOut, outSize, "%s\\%s", pBase, pChild );
	else
		V_strncpy( pOut, pBase, outSize );
}

static void GetExecutableDirectory( char *pOut, size_t outSize )
{
	char moduleName[MAX_PATH];
	moduleName[0] = '\0';
	Plat_GetModuleFilename( moduleName, sizeof( moduleName ) );
	V_StripFilename( moduleName );
	V_strncpy( pOut, moduleName, outSize );
}

static bool ResolveAddonsDirectory( char *pOut, size_t outSize )
{
	char workingDirectory[MAX_PATH];
	workingDirectory[0] = '\0';
#ifdef PLATFORM_WINDOWS_PC
	if ( !_getcwd( workingDirectory, sizeof( workingDirectory ) ) )
		workingDirectory[0] = '\0';
#endif

	char executableDirectory[MAX_PATH];
	GetExecutableDirectory( executableDirectory, sizeof( executableDirectory ) );

	std::vector<std::string> roots;
	const char *pGameArgument = CommandLine()->ParmValue( "-game", (const char *)NULL );
	if ( pGameArgument && pGameArgument[0] )
	{
		char gameDirectory[MAX_PATH];
		if ( V_IsAbsolutePath( pGameArgument ) || workingDirectory[0] == '\0' )
			V_strncpy( gameDirectory, pGameArgument, sizeof( gameDirectory ) );
		else
			AppendPath( gameDirectory, sizeof( gameDirectory ), workingDirectory, pGameArgument );
		roots.push_back( gameDirectory );
	}
	if ( workingDirectory[0] )
	{
		char candidate[MAX_PATH];
		AppendPath( candidate, sizeof( candidate ), workingDirectory, "hl2sb" );
		roots.push_back( candidate );
		roots.push_back( workingDirectory );
	}
	if ( executableDirectory[0] )
	{
		char candidate[MAX_PATH];
		AppendPath( candidate, sizeof( candidate ), executableDirectory, "..\\hl2sb" );
		roots.push_back( candidate );
		AppendPath( candidate, sizeof( candidate ), executableDirectory, ".." );
		roots.push_back( candidate );
	}

	for ( size_t i = 0; i < roots.size(); ++i )
	{
		char addons[MAX_PATH];
		AppendPath( addons, sizeof( addons ), roots[i].c_str(), "addons" );
		if ( DirExists( addons ) )
		{
			V_strncpy( pOut, addons, outSize );
			return true;
		}
	}
	return false;
}

//-----------------------------------------------------------------------------
// Pack content loading
//-----------------------------------------------------------------------------
static void LoadPackSources( const char *pPackDirectory )
{
	char stageDirectory[MAX_PATH];
	// Preferred layout puts sources under shaders/; a flat pack folder is also
	// accepted so a one-file pack stays simple.
	const char *directories[2] = { NULL, pPackDirectory };
	AppendPath( stageDirectory, sizeof( stageDirectory ), pPackDirectory, "shaders" );
	if ( DirExists( stageDirectory ) )
		directories[0] = stageDirectory;

	const char *vertexNames[] = { "material.vert", "world.vert" };
	const char *fragmentNames[] = { "material.frag", "world.frag" };

	for ( int directoryIndex = 0; directoryIndex < 2; ++directoryIndex )
	{
		const char *pDirectory = directories[directoryIndex];
		if ( !pDirectory )
			continue;
		char path[MAX_PATH];
		if ( s_GlobalVertex.empty() )
		{
			for ( size_t i = 0; i < ARRAYSIZE( vertexNames ); ++i )
			{
				AppendPath( path, sizeof( path ), pDirectory, vertexNames[i] );
				if ( ReadTextFile( path, s_GlobalVertex ) )
					break;
			}
		}
		if ( s_GlobalFragment.empty() )
		{
			for ( size_t i = 0; i < ARRAYSIZE( fragmentNames ); ++i )
			{
				AppendPath( path, sizeof( path ), pDirectory, fragmentNames[i] );
				if ( ReadTextFile( path, s_GlobalFragment ) )
					break;
			}
		}
	}

	// Per-material overrides live next to the whole-program sources.
	const char *pShaderDirectory = directories[0] ? directories[0] : pPackDirectory;
	std::vector<std::string> files;
	{
#ifdef PLATFORM_WINDOWS_PC
		char pattern[MAX_PATH];
		V_snprintf( pattern, sizeof( pattern ), "%s\\*.vert", pShaderDirectory );
		struct _finddata_t findData;
		intptr_t handle = _findfirst( pattern, &findData );
		if ( handle != -1 )
		{
			do
			{
				if ( ( findData.attrib & _A_SUBDIR ) == 0 )
					files.push_back( findData.name );
			}
			while ( _findnext( handle, &findData ) == 0 );
			_findclose( handle );
		}
#endif
	}

	for ( size_t i = 0; i < files.size(); ++i )
	{
		const std::string &fileName = files[i];
		const size_t nameLength = fileName.size() - 5; // strip ".vert"
		const std::string materialName = fileName.substr( 0, nameLength );
		// The whole-program names were already consumed above.
		if ( !V_stricmp( materialName.c_str(), "material" ) || !V_stricmp( materialName.c_str(), "world" ) )
			continue;

		GL46ShaderPackEntry_t entry;
		entry.m_Name = materialName;
		char path[MAX_PATH];
		AppendPath( path, sizeof( path ), pShaderDirectory, fileName.c_str() );
		if ( !ReadTextFile( path, entry.m_Vertex ) )
			continue;

		char fragmentName[MAX_PATH];
		V_snprintf( fragmentName, sizeof( fragmentName ), "%s.frag", materialName.c_str() );
		AppendPath( path, sizeof( path ), pShaderDirectory, fragmentName );
		ReadTextFile( path, entry.m_Fragment ); // a vertex-only override is legal
		s_Materials.push_back( entry );
	}
}

static void ClearState( void )
{
	s_PackName.clear();
	s_PackPath.clear();
	s_GlobalVertex.clear();
	s_GlobalFragment.clear();
	s_Materials.clear();
	s_bLoaded = false;
	s_LoadedStamp = 0;
	s_LoadedStatStamp = 0;
}

//-----------------------------------------------------------------------------
// Public API
//-----------------------------------------------------------------------------
bool GL46_ShaderPack_Load( const char *pPackName )
{
	ClearState();

	if ( pPackName && ( !V_stricmp( pPackName, "off" ) || !V_stricmp( pPackName, "none" ) || !V_stricmp( pPackName, "0" ) ) )
	{
		Msg( "[shaderapigl] shader packs disabled by mat_shaderpack=off\n" );
		return false;
	}

	char addonsDirectory[MAX_PATH];
	if ( !ResolveAddonsDirectory( addonsDirectory, sizeof( addonsDirectory ) ) )
	{
		Msg( "[shaderapigl] shader packs: no addons directory next to the game\n" );
		return false;
	}

	std::vector<std::string> candidates;
	if ( pPackName && pPackName[0] )
	{
		candidates.push_back( pPackName );
	}
	else
	{
		ListSubdirectories( addonsDirectory, candidates );
		// Deterministic choice when several packs are installed.  The default
		// pack is only there because nothing else was, so a pack that came
		// with an addon is tried before it.
		for ( size_t i = 0; i + 1 < candidates.size(); ++i )
			for ( size_t j = 0; j + 1 < candidates.size() - i; ++j )
			{
				const bool bDefault = !V_stricmp( candidates[j].c_str(), s_defaultPackName );
				const bool bNextDefault = !V_stricmp( candidates[j + 1].c_str(), s_defaultPackName );
				if ( bDefault > bNextDefault || ( bDefault == bNextDefault && V_stricmp( candidates[j].c_str(), candidates[j + 1].c_str() ) > 0 ) )
					std::swap( candidates[j], candidates[j + 1] );
			}
	}

	for ( size_t i = 0; i < candidates.size(); ++i )
	{
		char packDirectory[MAX_PATH];
		AppendPath( packDirectory, sizeof( packDirectory ), addonsDirectory, candidates[i].c_str() );
		if ( !DirExists( packDirectory ) )
		{
			if ( pPackName && pPackName[0] )
				Warning( "[shaderapigl] shader pack '%s' not found under %s\n", candidates[i].c_str(), addonsDirectory );
			continue;
		}

		LoadPackSources( packDirectory );
		if ( s_GlobalVertex.empty() && s_GlobalFragment.empty() && s_Materials.empty() )
			continue;

		s_PackName = candidates[i];
		s_PackPath = packDirectory;
		s_bLoaded = true;
		s_LoadedStamp = ComputeContentStamp( s_PackPath );
		s_LoadedStatStamp = ComputeStatStamp( s_PackPath );
		Msg( "[shaderapigl] shader pack '%s' loaded from %s (%s%s, %u material override(s))\n",
			 s_PackName.c_str(), s_PackPath.c_str(),
			 s_GlobalVertex.empty() ? "-" : "material.vert",
			 s_GlobalFragment.empty() ? "" : " + material.frag",
			 (unsigned)s_Materials.size() );
		return true;
	}

	return false;
}

void GL46_ShaderPack_Shutdown( void )
{
	ClearState();
}

const char *GL46_ShaderPack_GetName( void )
{
	return s_bLoaded ? s_PackName.c_str() : "";
}

const char *GL46_ShaderPack_GetPath( void )
{
	return s_bLoaded ? s_PackPath.c_str() : "";
}

bool GL46_ShaderPack_PollChanged( void )
{
	if ( !s_bLoaded )
		return false;
	// Directory metadata first: a pack with a few hundred example files costs one
	// scan per poll instead of one open per file.
	const uint64 statStamp = ComputeStatStamp( s_PackPath );
	if ( statStamp == s_LoadedStatStamp )
		return false;
	s_LoadedStatStamp = statStamp;
	// Metadata moved; only a content change is worth a recompile.
	return ComputeContentStamp( s_PackPath ) != s_LoadedStamp;
}

bool GL46_ShaderPack_GetGlobalProgram( GL46ShaderPackProgram_t &program )
{
	program.m_pVertex = s_GlobalVertex.empty() ? NULL : s_GlobalVertex.data();
	program.m_pFragment = s_GlobalFragment.empty() ? NULL : s_GlobalFragment.data();
	return program.m_pVertex != NULL || program.m_pFragment != NULL;
}

int GL46_ShaderPack_GetMaterialCount( void )
{
	return s_bLoaded ? (int)s_Materials.size() : 0;
}

const char *GL46_ShaderPack_GetMaterialName( int index )
{
	if ( !s_bLoaded || index < 0 || index >= (int)s_Materials.size() )
		return NULL;
	return s_Materials[index].m_Name.c_str();
}

bool GL46_ShaderPack_GetMaterialProgram( const char *pShaderName, GL46ShaderPackProgram_t &program )
{
	program.m_pVertex = NULL;
	program.m_pFragment = NULL;
	if ( !s_bLoaded || !pShaderName || !pShaderName[0] )
		return false;

	for ( size_t i = 0; i < s_Materials.size(); ++i )
	{
		const GL46ShaderPackEntry_t &entry = s_Materials[i];
		if ( V_stricmp( entry.m_Name.c_str(), pShaderName ) != 0 )
			continue;
		program.m_pVertex = entry.m_Vertex.empty() ? NULL : entry.m_Vertex.data();
		program.m_pFragment = entry.m_Fragment.empty() ? NULL : entry.m_Fragment.data();
		return program.m_pVertex != NULL || program.m_pFragment != NULL;
	}
	return false;
}

//-----------------------------------------------------------------------------
// Generating a pack from the default programs
//
// Nothing in addons ships GLSL until someone writes it, so the programs the
// renderer has built in are put on disk as the pack to start from.
//-----------------------------------------------------------------------------
// Creates a folder, or finds it there already.  On failure pError says why.
static bool MakeDirectory( const char *pPath, char *pError, size_t nErrorSize )
{
#ifdef PLATFORM_WINDOWS_PC
	if ( _mkdir( pPath ) == 0 || DirExists( pPath ) )
		return true;
	V_snprintf( pError, nErrorSize, "%s (%s)", pPath, strerror( errno ) );
	return false;
#else
	V_snprintf( pError, nErrorSize, "%s (not supported on this platform)", pPath );
	return false;
#endif
}

static bool WriteTextFile( const char *pPath, const char *pText )
{
	FILE *pFile = fopen( pPath, "wb" );
	if ( !pFile )
		return false;
	const size_t nLength = strlen( pText );
	const size_t nWritten = fwrite( pText, 1, nLength, pFile );
	const bool bClosed = fclose( pFile ) == 0;
	return bClosed && nWritten == nLength;
}

// A pack or shader name doubles as a folder or file name here, so it may not
// be a path.
static bool IsPlainName( const char *pName )
{
	if ( !pName || !pName[0] || pName[0] == '.' )
		return false;
	for ( ; *pName; ++pName )
	{
		if ( strchr( "\\/:*?\"<>|", *pName ) )
			return false;
	}
	return true;
}

// One <ShaderName>.vert / .frag pair, from the default program of the
// shader's family.
static int WriteShaderFiles( const char *pShaderDirectory, const char *pShaderName, GL46ShaderFamily_t family,
							 bool bOverwrite )
{
	int nWritten = 0;
	for ( int bVertex = 1; bVertex >= 0; --bVertex )
	{
		char path[MAX_PATH];
		AppendPath( path, sizeof( path ), pShaderDirectory, pShaderName );
		V_strncat( path, bVertex ? ".vert" : ".frag", sizeof( path ), COPY_ALL_CHARACTERS );
		if ( !bOverwrite && FileExists( path ) )
			continue;
		if ( WriteTextFile( path, GL46_GetFamilySource( family, bVertex != 0 ) ) )
			++nWritten;
		else
			Warning( "[shaderapigl] could not write %s\n", path );
	}
	return nWritten;
}

int GL46_ShaderPack_Generate( const char *pPackName, const char *pShaderName, bool bOverwrite )
{
	const bool bOne = pShaderName && pShaderName[0];
	if ( !IsPlainName( pPackName ) || ( bOne && !IsPlainName( pShaderName ) ) )
	{
		Warning( "[shaderapigl] '%s' is not a name a shader pack file can have\n", pPackName ? pPackName : "" );
		return -1;
	}
	char addonsDirectory[MAX_PATH];
	if ( !ResolveAddonsDirectory( addonsDirectory, sizeof( addonsDirectory ) ) )
	{
		Warning( "[shaderapigl] no addons directory next to the game; the default programs stay built in\n" );
		return -1;
	}
	char packDirectory[MAX_PATH], shaderDirectory[MAX_PATH];
	AppendPath( packDirectory, sizeof( packDirectory ), addonsDirectory, pPackName );
	AppendPath( shaderDirectory, sizeof( shaderDirectory ), packDirectory, "shaders" );
	char error[MAX_PATH + 64];
	if ( !MakeDirectory( packDirectory, error, sizeof( error ) ) || !MakeDirectory( shaderDirectory, error, sizeof( error ) ) )
	{
		Warning( "[shaderapigl] cannot create %s; the default programs stay built in\n", error );
		return -1;
	}

	int nWritten = 0;
	bool bKnown = false;
	for ( int i = 0; i < GL46_GetDefaultShaderCount(); ++i )
	{
		const char *pName = GL46_GetDefaultShaderName( i );
		if ( bOne && V_stricmp( pName, pShaderName ) != 0 )
			continue;
		bKnown = true;
		nWritten += WriteShaderFiles( shaderDirectory, pName, GL46_GetDefaultShaderFamily( i ), bOverwrite );
	}
	// A shader the table does not know gets the program its name suggests.
	if ( bOne && !bKnown )
		nWritten += WriteShaderFiles( shaderDirectory, pShaderName, GL46_GetShaderFamily( pShaderName ), bOverwrite );
	return nWritten;
}

bool GL46_ShaderPack_GenerateDefault( void )
{
	char addonsDirectory[MAX_PATH];
	if ( !ResolveAddonsDirectory( addonsDirectory, sizeof( addonsDirectory ) ) )
		return false;	// nowhere to write to; GL46_ShaderPack_Load has said so
	// Only files that are missing: what was edited is left alone.
	const int nWritten = GL46_ShaderPack_Generate( s_defaultPackName, NULL, false );
	if ( nWritten < 0 )
		return false;
	if ( nWritten > 0 )
		Msg( "[shaderapigl] no addon ships GLSL: %d file(s) of the default programs written to addons/%s/shaders\n",
			 nWritten, s_defaultPackName );
	return true;
}

const char *GL46_ShaderPack_GetDefaultPackName( void )
{
	return s_defaultPackName;
}

void GL46_ShaderPack_List( void )
{
	char addonsDirectory[MAX_PATH];
	if ( !ResolveAddonsDirectory( addonsDirectory, sizeof( addonsDirectory ) ) )
	{
		Msg( "[shaderapigl] no addons directory next to the game\n" );
		return;
	}
	std::vector<std::string> packs;
	ListSubdirectories( addonsDirectory, packs );
	for ( size_t i = 0; i + 1 < packs.size(); ++i )
		for ( size_t j = 0; j + 1 < packs.size() - i; ++j )
			if ( V_stricmp( packs[j].c_str(), packs[j + 1].c_str() ) > 0 )
				std::swap( packs[j], packs[j + 1] );

	Msg( "[shaderapigl] shader packs under %s%s:\n", addonsDirectory,
		 s_bLoaded ? "" : "; none active, the built-in default programs are in use" );
	for ( size_t i = 0; i < packs.size(); ++i )
	{
		const std::string &name = packs[i];
		char directory[MAX_PATH];
		AppendPath( directory, sizeof( directory ), addonsDirectory, name.c_str() );
		std::vector<std::string> files;
		ListSourceFiles( directory, files );	// a flat pack folder
		char shaders[MAX_PATH];
		AppendPath( shaders, sizeof( shaders ), directory, "shaders" );
		if ( DirExists( shaders ) )
		{
			ListSourceFiles( shaders, files );
			V_strncpy( directory, shaders, sizeof( directory ) );
		}
		Msg( "  %s%s: %u GLSL file(s) in %s\n", name.c_str(),
			 s_bLoaded && !V_stricmp( name.c_str(), s_PackName.c_str() ) ? " (active)" : "", (unsigned)files.size(),
			 directory );
	}
	if ( packs.empty() )
		Msg( "  (none)\n" );
}
