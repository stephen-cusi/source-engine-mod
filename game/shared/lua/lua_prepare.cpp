//========== Copyleft © 2011, Team Sandbox, Some rights reserved. ===========//
//
// Purpose: worker pool that prepares Lua sources (see lua_prepare.h).
//
//===========================================================================//

#include "cbase.h"
#include "lua_prepare.h"

#include "filesystem.h"
#include "tier0/threadtools.h"
#include "tier0/icommandline.h"
#include "tier1/convar.h"
#include "tier1/strtools.h"

#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>

// The GLua dialect rewrite lives with the loader; it is a pure function over
// bytes and touches no Lua state, so workers may call it.
extern bool HL2SB_RewriteGLuaSource( const char *pIn, int nLen, char **ppOut, size_t *pnOut );

namespace
{

struct LuaPrepareResult_t
{
	char *m_pText;
	int m_nLength;
};

// Serialises the two paths so the benchmark can compare them byte for byte.
bool PrepareSourceBuffer( const char *path, char **ppOut, int *pnLength )
{
	*ppOut = NULL;
	*pnLength = 0;

	if ( !g_pFullFileSystem || !path || !path[0] )
		return false;

	FileHandle_t fh = g_pFullFileSystem->Open( path, "rb", "MOD" );
	if ( fh == FILESYSTEM_INVALID_HANDLE )
		return false;

	const int nSize = g_pFullFileSystem->Size( fh );
	char *pRaw = (char *)malloc( (size_t)nSize + 1 );
	int nRead = 0;
	if ( pRaw )
		nRead = g_pFullFileSystem->ReadEx( pRaw, nSize, nSize, fh );
	g_pFullFileSystem->Close( fh );

	if ( !pRaw || nRead <= 0 )
	{
		free( pRaw );
		return false;
	}

	int nClean = 0;
	for ( int i = 0; i < nRead; ++i )
	{
		if ( pRaw[i] != '\r' )
			pRaw[nClean++] = pRaw[i];
	}

	char *pOut = NULL;
	size_t nOut = 0;
	const bool bOk = HL2SB_RewriteGLuaSource( pRaw, nClean, &pOut, &nOut );
	free( pRaw );
	if ( !bOk || !pOut )
		return false;

	*ppOut = pOut;
	*pnLength = (int)nOut;
	return true;
}

CThreadMutex s_JobMutex;
CThreadMutex s_ResultMutex;
CThreadMutex s_ScannedMutex;
CThreadMutex s_StatsMutex;
CThreadMutex s_IdleMutex;

std::deque<std::string> s_Jobs;
std::map<std::string, LuaPrepareResult_t> s_Results;
std::set<std::string> s_ScannedDirs;
std::set<std::string> s_QueuedPaths;
std::vector<CThread *> s_Workers;

CThreadEvent s_WorkEvent( false );
// Manual-reset on purpose: CThreadEvent::Check() is Wait( 0 ), and a successful
// wait CONSUMES an auto-reset event.  With the default (auto-reset) event only
// ONE worker ever observed the exit signal, the other seven kept looping forever
// and LuaPrepare_Shutdown() blocked in Join() -- the hard freeze on map change
// and on quit (luasrc_shutdown -> LuaPrepare_Shutdown).
CThreadEvent s_ExitEvent( true );
CThreadEvent s_IdleEvent( false );

int s_nActiveWorkers = 0;
int s_nThreads = 0;
bool s_bInitialized = false;
// Set while LuaPrepare_Shutdown() runs.  Loaders still execute during shutdown
// (the GM:ShutDown hook, the tail of a directory walk), and spinning the pool
// back up there would leave workers running while the search paths are torn
// down.  Take()/Prefetch() fall back to the synchronous path instead.
bool s_bShuttingDown = false;

uint64 s_nQueued = 0, s_nDone = 0, s_nHits = 0, s_nMisses = 0, s_nBytes = 0;
double s_flWorkerSeconds = 0;
size_t s_nStoredBytes = 0;

// Bounds: a directory walk of a big addon can queue a lot of files; prepared
// buffers are dropped as soon as a loader consumes them.
const size_t kMaxQueuedJobs = 8192;
const size_t kMaxStoredBytes = 96u * 1024u * 1024u;

std::string NormalizePath( const char *path )
{
	std::string s = path ? path : "";
	for ( size_t i = 0; i < s.size(); ++i )
	{
		if ( s[i] == '\\' )
			s[i] = '/';
		s[i] = (char)tolower( (unsigned char)s[i] );
	}
	return s;
}

void SignalIdleIfDone()
{
	AUTO_LOCK( s_IdleMutex );
	if ( s_nActiveWorkers == 0 && s_Jobs.empty() )
		s_IdleEvent.Set();
}

void Enqueue( const std::string &path, bool bDedupe )
{
	const std::string key = NormalizePath( path.c_str() );
	{
		AUTO_LOCK( s_JobMutex );
		if ( bDedupe && s_QueuedPaths.count( key ) )
			return;
		if ( s_Jobs.size() >= kMaxQueuedJobs )
			return;
		s_QueuedPaths.insert( key );
		s_Jobs.push_back( key );
		++s_nQueued;
	}
	AUTO_LOCK( s_IdleMutex );
	s_IdleEvent.Reset();
	s_WorkEvent.Set();
}

class CLuaPrepareWorker : public CThread
{
public:
	CLuaPrepareWorker()
	{
		SetName( "HL2SB_LuaPrepare" );
	}

	int Run() override
	{
		while ( !s_ExitEvent.Check() )
		{
			std::string job;
			bool bHaveJob = false;
			{
				AUTO_LOCK( s_JobMutex );
				if ( !s_Jobs.empty() )
				{
					job = s_Jobs.front();
					s_Jobs.pop_front();
					bHaveJob = true;
				}
			}

			if ( !bHaveJob )
			{
				s_WorkEvent.Wait( 50 );
				continue;
			}

			{
				AUTO_LOCK( s_IdleMutex );
				++s_nActiveWorkers;
				s_IdleEvent.Reset();
			}

			const double flStart = Plat_FloatTime();
			char *pText = NULL;
			int nLength = 0;
			const bool bOk = PrepareSourceBuffer( job.c_str(), &pText, &nLength );
			const double flElapsed = Plat_FloatTime() - flStart;

			{
				AUTO_LOCK( s_ResultMutex );
				if ( bOk )
				{
					LuaPrepareResult_t result = { pText, nLength };
					if ( s_nStoredBytes + (size_t)nLength > kMaxStoredBytes )
					{
						// Over budget: drop it rather than grow without bound.
						free( pText );
					}
					else
					{
						s_Results[job] = result;
						s_nStoredBytes += (size_t)nLength;
					}
				}
			}

			{
				AUTO_LOCK( s_StatsMutex );
				++s_nDone;
				s_flWorkerSeconds += flElapsed;
				if ( bOk )
					s_nBytes += (uint64)nLength;
			}

			{
				AUTO_LOCK( s_IdleMutex );
				--s_nActiveWorkers;
			}
			SignalIdleIfDone();
		}

		return 0;
	}
};

} // namespace

static void RunPrepareBench( const char *directory, int nMaxFiles );
static void CollectLuaFiles( const std::string &dir, std::vector<std::string> &files, int nDepth );

void LuaPrepare_Init()
{
	if ( s_bInitialized || s_bShuttingDown )
		return;
	s_bInitialized = true;

	// A previous shutdown left the exit event signalled; clear it, or every new
	// worker returns from Run() immediately and the pool silently does nothing
	// for the rest of the process (all loads fall back to the synchronous path).
	s_ExitEvent.Reset();

	int nThreads = 4;
	if ( CommandLine() && CommandLine()->FindParm( "-lua_prepare_threads" ) )
		nThreads = atoi( CommandLine()->ParmValue( "-lua_prepare_threads", "4" ) );
	if ( nThreads <= 0 )
		return;

	s_nThreads = MIN( nThreads, 8 );
	for ( int i = 0; i < s_nThreads; ++i )
	{
		CLuaPrepareWorker *pWorker = new CLuaPrepareWorker();
		if ( pWorker->Start() )
			s_Workers.push_back( pWorker );
		else
			delete pWorker;
	}
	s_nThreads = (int)s_Workers.size();
	if ( s_nThreads > 0 )
		Msg( "[Lua] prepare: %d worker thread(s) for script loading\n", s_nThreads );

	// Measurement hook: run the sync-vs-pool comparison early, without needing
	// console input, so the numbers land in the load log.
	if ( CommandLine() && CommandLine()->FindParm( "-lua_prepare_bench" ) )
		RunPrepareBench( CommandLine()->ParmValue( "-lua_prepare_bench", "lua/includes" ), 4000 );
}

void LuaPrepare_Shutdown()
{
	if ( s_bShuttingDown )
		return;
	s_bShuttingDown = true;

	if ( !s_bInitialized )
	{
		s_bShuttingDown = false;
		return;
	}
	s_bInitialized = false;

	s_ExitEvent.Set();
	// A worker only ever sits in a filesystem read, so this join is normally a
	// few milliseconds.  If one ever does take longer, leaking it and logging is
	// strictly better than freezing the game inside Host_Shutdown / a map
	// change: the caller (luasrc_shutdown) runs on the main thread.
	const unsigned nJoinTimeoutMs = 5000;
	for ( size_t i = 0; i < s_Workers.size(); ++i )
	{
		s_WorkEvent.Set();
		if ( !s_Workers[i]->Join( nJoinTimeoutMs ) )
		{
			Warning( "[Lua] prepare: worker %d did not stop within %u ms; leaking it\n",
				(int)i, nJoinTimeoutMs );
			continue;	// deleting a still-running CThread would fault
		}
		delete s_Workers[i];
	}
	s_Workers.clear();
	s_nThreads = 0;

	// The queued work and the directory cache belong to the level that asked for
	// them.  Keeping them across a map change would also suppress every future
	// prefetch (PrefetchDirectory returns early for a directory it has seen).
	{
		AUTO_LOCK( s_JobMutex );
		s_Jobs.clear();
		s_QueuedPaths.clear();
	}
	{
		AUTO_LOCK( s_ScannedMutex );
		s_ScannedDirs.clear();
	}

	AUTO_LOCK( s_ResultMutex );
	for ( std::map<std::string, LuaPrepareResult_t>::iterator it = s_Results.begin(); it != s_Results.end(); ++it )
		free( it->second.m_pText );
	s_Results.clear();
	s_nStoredBytes = 0;

	s_bShuttingDown = false;
}

void LuaPrepare_PrefetchDirectory( const char *path )
{
	LuaPrepare_Init();
	if ( s_nThreads <= 0 )
		return;

	char dir[MAX_PATH];
	Q_strncpy( dir, path ? path : "", sizeof( dir ) );
	Q_FixSlashes( dir, '/' );
	char *pSlash = strrchr( dir, '/' );
	if ( !pSlash )
		return;
	*pSlash = '\0';
	if ( !dir[0] )
		return;

	// A directory scan is cheap compared to loading its files, and each one is
	// done once so a loader that revisits a directory does not re-enqueue it.
	{
		const std::string key = NormalizePath( dir );
		AUTO_LOCK( s_ScannedMutex );
		if ( s_ScannedDirs.count( key ) )
			return;
		s_ScannedDirs.insert( key );
	}

	char pattern[MAX_PATH];
	Q_snprintf( pattern, sizeof( pattern ), "%s/*.lua", dir );

	FileFindHandle_t fh;
	const char *pName = g_pFullFileSystem->FindFirstEx( pattern, "MOD", &fh );
	while ( pName )
	{
		if ( pName[0] != '.' )
		{
			char full[MAX_PATH];
			Q_snprintf( full, sizeof( full ), "%s/%s", dir, pName );
			Enqueue( full, true );
		}
		pName = g_pFullFileSystem->FindNext( fh );
	}
	g_pFullFileSystem->FindClose( fh );
}

bool LuaPrepare_Take( const char *path, LuaPreparedSource_t &out )
{
	out.m_pText = NULL;
	out.m_nLength = 0;

	LuaPrepare_Init();
	if ( s_nThreads <= 0 )
		return false;

	const std::string key = NormalizePath( path );

	AUTO_LOCK( s_ResultMutex );
	std::map<std::string, LuaPrepareResult_t>::iterator it = s_Results.find( key );
	if ( it == s_Results.end() )
	{
		AUTO_LOCK( s_StatsMutex );
		++s_nMisses;
		return false;
	}

	out.m_pText = it->second.m_pText;
	out.m_nLength = it->second.m_nLength;
	s_nStoredBytes -= (size_t)it->second.m_nLength;
	s_Results.erase( it );

	AUTO_LOCK( s_StatsMutex );
	++s_nHits;
	return true;
}

void LuaPrepare_GetStats( LuaPrepareStats_t &stats )
{
	AUTO_LOCK( s_StatsMutex );
	stats.m_nQueued = s_nQueued;
	stats.m_nDone = s_nDone;
	stats.m_nHits = s_nHits;
	stats.m_nMisses = s_nMisses;
	stats.m_nBytes = s_nBytes;
	stats.m_flWorkerSeconds = s_flWorkerSeconds;
	stats.m_nThreads = s_nThreads;
}

//-----------------------------------------------------------------------------
// Measurement: the same preparation work, once on the calling thread and once
// on the pool, comparing the buffers byte for byte.  This is what says whether
// the worker pool is worth its thread count.
//-----------------------------------------------------------------------------
static void CollectLuaFiles( const std::string &dir, std::vector<std::string> &files, int nDepth )
{
	if ( nDepth > 4 )
		return;

	char pattern[MAX_PATH];
	Q_snprintf( pattern, sizeof( pattern ), "%s/*", dir.c_str() );

	FileFindHandle_t fh;
	const char *pName = g_pFullFileSystem->FindFirstEx( pattern, "MOD", &fh );
	while ( pName )
	{
		if ( pName[0] != '.' )
		{
			char full[MAX_PATH];
			Q_snprintf( full, sizeof( full ), "%s/%s", dir.c_str(), pName );
			if ( g_pFullFileSystem->FindIsDirectory( fh ) )
				CollectLuaFiles( full, files, nDepth + 1 );
			else
			{
				const size_t nLen = Q_strlen( pName );
				if ( nLen > 4 && !Q_stricmp( pName + nLen - 4, ".lua" ) )
					files.push_back( full );
			}
		}
		pName = g_pFullFileSystem->FindNext( fh );
	}
	g_pFullFileSystem->FindClose( fh );
}

static uint64 HashBuffer( const char *pText, int nLength )
{
	uint64 hash = 1469598103934665603ull;
	for ( int i = 0; i < nLength; ++i )
	{
		hash ^= (unsigned char)pText[i];
		hash *= 1099511628211ull;
	}
	return hash;
}

static void RunPrepareBench( const char *directory, int nMaxFiles )
{
	LuaPrepare_Init();
	s_ExitEvent.Reset();

	std::vector<std::string> files;
	CollectLuaFiles( directory, files, 0 );
	const int nMax = nMaxFiles;
	if ( nMax > 0 && (int)files.size() > nMax )
		files.resize( nMax );
	if ( files.empty() )
	{
		Msg( "[Lua] prepare bench: no .lua files under '%s'\n", directory );
		return;
	}

	// Synchronous reference pass.
	std::vector<uint64> syncHashes;
	syncHashes.reserve( files.size() );
	uint64 nSyncBytes = 0;
	const double flSyncStart = Plat_FloatTime();
	for ( size_t i = 0; i < files.size(); ++i )
	{
		char *pText = NULL;
		int nLength = 0;
		if ( PrepareSourceBuffer( files[i].c_str(), &pText, &nLength ) )
		{
			nSyncBytes += (uint64)nLength;
			syncHashes.push_back( HashBuffer( pText, nLength ) );
			free( pText );
		}
		else
			syncHashes.push_back( 0 );
	}
	const double flSyncMs = ( Plat_FloatTime() - flSyncStart ) * 1000.0;

	// A second synchronous pass with a warm file cache: this is the honest
	// baseline for a parallel run that follows it.
	const double flWarmStart = Plat_FloatTime();
	for ( size_t i = 0; i < files.size(); ++i )
	{
		char *pText = NULL;
		int nLength = 0;
		if ( PrepareSourceBuffer( files[i].c_str(), &pText, &nLength ) )
			free( pText );
	}
	const double flWarmMs = ( Plat_FloatTime() - flWarmStart ) * 1000.0;

	// Parallel pass over the same set.
	LuaPrepareStats_t before;
	LuaPrepare_GetStats( before );
	const double flParStart = Plat_FloatTime();
	for ( size_t i = 0; i < files.size(); ++i )
		Enqueue( std::string( files[i] ), false );
	s_IdleEvent.Wait( 60000 );

	int nMatched = 0, nMismatched = 0, nMissing = 0;
	for ( size_t i = 0; i < files.size(); ++i )
	{
		LuaPreparedSource_t prepared = { NULL, 0 };
		if ( !LuaPrepare_Take( files[i].c_str(), prepared ) )
		{
			++nMissing;
			continue;
		}
		const uint64 hash = HashBuffer( prepared.m_pText, prepared.m_nLength );
		if ( syncHashes[i] == 0 ? false : hash == syncHashes[i] )
			++nMatched;
		else
			++nMismatched;
		free( prepared.m_pText );
	}
	const double flParMs = ( Plat_FloatTime() - flParStart ) * 1000.0;

	LuaPrepareStats_t after;
	LuaPrepare_GetStats( after );

	Msg( "[Lua] prepare bench: files=%d %.1f MiB | sync cold=%.0fms warm=%.0fms parallel=%.0fms (%.2fx vs warm, %d threads) | "
		 "matched=%d mismatched=%d missing=%d | worker total=%.0fms queue=%llu\n",
		 (int)files.size(), nSyncBytes / (1024.0 * 1024.0), flSyncMs, flWarmMs, flParMs,
		 flParMs > 0 ? flWarmMs / flParMs : 0.0, after.m_nThreads, nMatched, nMismatched, nMissing,
		 after.m_flWorkerSeconds * 1000.0, (unsigned long long)( after.m_nQueued - before.m_nQueued ) );
}

CON_COMMAND( hl2sb_lua_prepare_bench, "Measure Lua source preparation: sync vs worker pool" )
{
	if ( args.ArgC() < 2 )
	{
		Msg( "usage: hl2sb_lua_prepare_bench <directory> [max files]\n" );
		return;
	}
	RunPrepareBench( args[1], args.ArgC() >= 3 ? atoi( args[2] ) : 2000 );
}

CON_COMMAND( hl2sb_lua_prepare_stats, "Report Lua source preparation counters" )
{
	LuaPrepareStats_t stats;
	LuaPrepare_GetStats( stats );
	Msg( "[Lua] prepare: threads=%d queued=%llu done=%llu hits=%llu misses=%llu %.1f MiB worker=%.0fms\n",
		 stats.m_nThreads, (unsigned long long)stats.m_nQueued, (unsigned long long)stats.m_nDone,
		 (unsigned long long)stats.m_nHits, (unsigned long long)stats.m_nMisses, stats.m_nBytes / (1024.0 * 1024.0),
		 stats.m_flWorkerSeconds * 1000.0 );
}
