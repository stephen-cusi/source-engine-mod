//========== Copyleft © 2011, Team Sandbox, Some rights reserved. ===========//
//
// Purpose: prepare Lua script sources off the main thread.
//
//          Lua itself is a single-threaded execution model: one lua_State may
//          not be entered by two threads, and loading a script is
//          "read -> normalise -> GLua rewrite -> compile -> execute" where only
//          the last step needs the state.  This module moves everything before
//          execution (the engine-filesystem read, CRLF normalisation and the
//          GLua dialect rewrite) onto a small worker pool, so the main thread
//          spends its time on the Lua bytecode compiler and the script's side
//          effects instead of waiting for the filesystem.
//
//          Sources are prepared for the whole directory a loader is walking
//          when its first file is requested, so subsequent files are usually
//          ready before the loader asks for them.  Buffers are bit-identical to
//          the synchronous path; if a file is not ready yet, the caller simply
//          falls back to reading it on the main thread.
//
//===========================================================================//

#ifndef LUA_PREPARE_H
#define LUA_PREPARE_H

#include "tier0/platform.h"

struct LuaPreparedSource_t
{
	char *m_pText;
	int m_nLength;
};

// Idempotent; called lazily by the entry points below.
void LuaPrepare_Init();
void LuaPrepare_Shutdown();

// Ask the workers to prepare every "*.lua" file in the directory that holds
// `path`.  Each directory is scanned once per process, on the calling thread.
void LuaPrepare_PrefetchDirectory( const char *path );

// Consume a prepared buffer for `path`.  Returns false when nothing is ready,
// in which case the caller must use its synchronous path.
bool LuaPrepare_Take( const char *path, LuaPreparedSource_t &out );

struct LuaPrepareStats_t
{
	uint64 m_nQueued;
	uint64 m_nDone;
	uint64 m_nHits;
	uint64 m_nMisses;
	uint64 m_nBytes;
	double m_flWorkerSeconds;
	int m_nThreads;
};
void LuaPrepare_GetStats( LuaPrepareStats_t &stats );

#endif // LUA_PREPARE_H
