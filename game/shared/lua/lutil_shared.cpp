//========= Copyright © 1996-2005, Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
//=============================================================================//

#define lutil_shared_cpp

#include "cbase.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "lbaseentity_shared.h"
#include "lbaseplayer_shared.h"
#include "lgametrace.h"
#include "mathlib/lvector.h"
#include "cmodel.h"
#include "collisionutils.h"
#include "engine/IEngineSound.h"
#include "tier1/keyvaluesjson.h"	// HL2SB GMod compat: util.JSONToTable decode
#include "tier1/checksum_crc.h"		// HL2SB GMod compat: util.CRC
#include "tier1/checksum_md5.h"		// HL2SB GMod compat: util.MD5
#include "tier1/checksum_sha1.h"	// HL2SB GMod compat: util.SHA1
#include "../../../utils/lzma/C/LzmaEnc.h"	// HL2SB GMod compat: util.Compress (SDK encoder linked from tier1)
#include "../../../utils/lzma/C/LzmaDec.h"	// HL2SB GMod compat: util.Decompress (decoder linked from tier1)
#include "vphysics_interface.h"		// HL2SB GMod compat: surfacedata_t / IPhysicsSurfaceProps
#include "activitylist.h"
#include "filesystem.h"
#include "decals.h"
#include "tier1/lzmaDecoder.h"		// HL2SB GMod compat: CLZMA ("LZMA!" blobs)
#include "model_types.h"
#include "eventlist.h"				// HL2SB GMod compat: util.GetAnimEvent*By*
#include "ltakedamageinfo.h"		// HL2SB GMod compat: util.BlastDamageInfo
// HL2SB: CSoundEnvelopeController, which owns the engine's CSoundPatch objects.
// CSoundPatch itself is defined only inside game/shared/soundenvelope.cpp, so
// the controller interface is the only public handle on it -- which is exactly
// what the GMod audio channel below needs (see luasrc_CreateSound).
#include "soundenvelope.h"
#include "leffect_dispatch_data.h"
#include <lColor.h>
#include <climits>
#include "hl2sb_framestats_cat.h"	// HL2SB frame profiler: per-category buckets

#include "datacache/imdlcache.h"
#include "istudiorender.h"
#include "mathlib/lvmatrix.h"
#include "materialsystem/imaterial.h"

#ifdef CLIENT_DLL
#include "materialsystem/limaterial.h"
#include "engine/imaterialdecals.h"
#include "engine/iopgmdecalremoval.h"
#include "engine/IStaticPropMgr.h"
#include "engine/ICollideable.h"
#include "engine/ivmodelinfo.h"
#include "c_te_effect_dispatch.h"
#include "c_pixel_visibility.h"
#include "ivieweffects.h"
#include "shake.h"
#include "physpropclientside.h"
#include "c_soundscape.h"
#include "c_user_message_register.h"
// HL2SB: GMod's lua/effects/*.lua spawner (game/client/lua/lua_effects.cpp).
// Declared here for the same reason c_te_effect_dispatch.cpp declares it: this
// file is not compiled with game/client/lua on its include path.
bool HL2SB_CreateLuaEffect( const char *pszName, const CEffectData &data );
#else
#include "te_effect_dispatch.h"
#include "SpriteTrail.h"
#include "util.h"
#include "hl2mp/hl2mp_gamerules.h"
#include "recipientfilter.h"
#include "lrecipientfilter.h"
#include "enginecallback.h"
#include "physics.h"
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"
#include <stdarg.h>
#include "utldict.h"

static lua_State *s_cleanupState = NULL;
static int s_cleanupFilter = LUA_NOREF;
static int s_cleanupCallback = LUA_NOREF;
static bool s_cleanupPending = false;
static bool s_cleanupRunning = false;
static bool s_cleanupDontSend = false;

#ifndef CLIENT_DLL
extern bool HL2SB_IsEntityDeleteCleanupActive();

bool HL2SB_CleanupFilterMatches( const char *classname )
{
  if ( !s_cleanupRunning || !s_cleanupState || s_cleanupFilter == LUA_NOREF || !classname )
    return false;
  lua_State *state = s_cleanupState;
  const int top = lua_gettop( state );
  lua_rawgeti( state, LUA_REGISTRYINDEX, s_cleanupFilter );
  if ( !lua_istable( state, -1 ) ) {
    lua_settop( state, top );
    return false;
  }
  bool match = false;
  lua_pushnil( state );
  while ( lua_next( state, -2 ) ) {
    const char *value = lua_type( state, -1 ) == LUA_TSTRING ? lua_tostring( state, -1 ) : NULL;
    if ( value && Q_strcmp( value, classname ) == 0 ) match = true;
    lua_pop( state, 1 );
    if ( match ) break;
  }
  lua_settop( state, top );
  return match;
}

bool HL2SB_IsNativeCleanupInProgress() { return s_cleanupRunning; }
#else
extern void HL2SB_ClearHairballs();
#endif

static void HL2SB_CleanupHook( lua_State *state, const char *name )
{
  if ( !state ) return;
  const int top = lua_gettop( state );
  lua_checkstack( state, 32 );
  LUA_CALL_HOOK_FOR_STATE_BEGIN( state, name );
  LUA_CALL_HOOK_FOR_STATE_END( state, 0, 0 );
  lua_settop( state, top );
}

static void HL2SB_RunNativeCleanup( lua_State *state, bool dontSend )
{
  s_cleanupRunning = true;
  HL2SB_CleanupHook( state, "PreCleanupMap" );
#ifdef CLIENT_DLL
  (void)dontSend;
  C_PhysPropClientside::RecreateAll();
  engine->ClientCmd( "r_cleardecals\n" );
  if ( enginesound ) enginesound->StopAllSounds( true );
  Soundscape_OnStopAllSounds();
  HL2SB_ClearHairballs();
#else
  CHL2MPRules *rules = dynamic_cast<CHL2MPRules *>( GameRules() );
  if ( rules ) rules->CleanUpMap();
  if ( !dontSend ) {
    CBroadcastRecipientFilter filter;
    filter.MakeReliable();
    UserMessageBegin( filter, "game.CleanUpMap()" );
    MessageEnd();
  }
#endif
  HL2SB_CleanupHook( state, "PostCleanupMap" );
  s_cleanupRunning = false;
}

#ifndef CLIENT_DLL
static void HL2SB_LoadPendingSave()
{
  if ( !L || !gpGlobals || !GameRules() ) return;
  ConVarRef pending( "hl2sb_gms_pending" );
  if ( !pending.IsValid() || !pending.GetString()[0] ) return;

  const char *path = pending.GetString();
  if ( Q_strnicmp( path, "saves/", 6 ) || Q_strstr( path, ".." ) ||
       Q_strstr( path + 6, "/" ) || Q_strstr( path, "\\" ) || Q_strstr( path, ":" ) ) {
    pending.SetValue( "" );
    return;
  }
  CUtlBuffer data( 0, 0, 0 );
  if ( !filesystem->ReadFile( path, "MOD", data ) || data.TellPut() < 8 ||
       Q_memcmp( data.Base(), "GMS3", 4 ) ) {
    Warning( "gm_load: unable to read save\n" );
    pending.SetValue( "" );
    return;
  }
  const char *bytes = (const char *)data.Base();
  const int length = data.TellPut();
  int end = 4;
  while ( end < length && bytes[end] ) ++end;
  if ( end == length || end == 4 ) { pending.SetValue( "" ); return; }
  if ( Q_stricmp( bytes + 4, STRING( gpGlobals->mapname ) ) ) return;
  int offset = end + 1;
  if ( offset + 5 <= length && !Q_memcmp( bytes + offset, "WSID:", 5 ) ) {
    while ( offset < length && bytes[offset] ) ++offset;
    if ( offset == length ) { pending.SetValue( "" ); return; }
    ++offset;
  }
  if ( length - offset < 13 ) { pending.SetValue( "" ); return; }

  const int top = lua_gettop( L );
  lua_checkstack( L, 8 );
  lua_getglobal( L, "hook" );
  if ( !lua_istable( L, -1 ) ) { lua_settop( L, top ); return; }
  lua_getfield( L, -1, "Call" );
  if ( !lua_isfunction( L, -1 ) ) { lua_settop( L, top ); return; }
  lua_remove( L, -2 );
  lua_pushstring( L, "LoadGModSave" );
  lua_pushnil( L );
  lua_pushlstring( L, bytes + offset, length - offset );
  lua_pushstring( L, bytes + 4 );
  lua_pushnumber( L, 0 );
  pending.SetValue( "" );
  luasrc_pcall( L, 5, 0, 0 );
  lua_settop( L, top );
}
#endif

void HL2SB_CleanupTick()
{
#ifndef CLIENT_DLL
  HL2SB_LoadPendingSave();
#endif
  if ( !s_cleanupPending || s_cleanupRunning || !s_cleanupState ) return;
#ifndef CLIENT_DLL
  if ( HL2SB_IsEntityDeleteCleanupActive() || PhysIsInCallback() ) return;
#endif
  lua_State *state = s_cleanupState;
  const int callback = s_cleanupCallback;
  const int filter = s_cleanupFilter;
  const bool dontSend = s_cleanupDontSend;
  s_cleanupPending = false;
  HL2SB_RunNativeCleanup( state, dontSend );
  s_cleanupCallback = LUA_NOREF;
  s_cleanupFilter = LUA_NOREF;
  s_cleanupState = NULL;
  if ( callback != LUA_NOREF ) {
    lua_rawgeti( state, LUA_REGISTRYINDEX, callback );
    if ( lua_isfunction( state, -1 ) ) luasrc_pcall( state, 0, 0, 0 );
    else lua_pop( state, 1 );
    luaL_unref( state, LUA_REGISTRYINDEX, callback );
  }
  if ( filter != LUA_NOREF ) luaL_unref( state, LUA_REGISTRYINDEX, filter );
}

void HL2SB_CleanupShutdown( lua_State *state )
{
  if ( state != s_cleanupState ) return;
  if ( s_cleanupCallback != LUA_NOREF ) luaL_unref( state, LUA_REGISTRYINDEX, s_cleanupCallback );
  if ( s_cleanupFilter != LUA_NOREF ) luaL_unref( state, LUA_REGISTRYINDEX, s_cleanupFilter );
  s_cleanupCallback = s_cleanupFilter = LUA_NOREF;
  s_cleanupState = NULL;
  s_cleanupPending = s_cleanupRunning = false;
}

int HL2SB_LuaGameCleanUpMap( lua_State *state )
{
  if ( s_cleanupRunning || s_cleanupPending )
    return luaL_error( state, "Cannot run game.CleanUpMap while it is already running!" );
#ifndef CLIENT_DLL
  if ( HL2SB_IsEntityDeleteCleanupActive() || PhysIsInCallback() )
    return luaL_error( state, "Cannot run game.CleanUpMap while deleting entities!" );
  if ( !lua_isnoneornil( state, 2 ) ) luaL_checktype( state, 2, LUA_TTABLE );
#endif
  if ( !lua_isnoneornil( state, 3 ) ) luaL_checktype( state, 3, LUA_TFUNCTION );
  s_cleanupState = state;
  s_cleanupDontSend = lua_toboolean( state, 1 ) != 0;
#ifndef CLIENT_DLL
  if ( lua_istable( state, 2 ) ) {
    lua_pushvalue( state, 2 );
    s_cleanupFilter = luaL_ref( state, LUA_REGISTRYINDEX );
  }
#endif
  if ( lua_isfunction( state, 3 ) ) {
    lua_pushvalue( state, 3 );
    s_cleanupCallback = luaL_ref( state, LUA_REGISTRYINDEX );
    s_cleanupPending = true;
    return 0;
  }
  const int filter = s_cleanupFilter;
  HL2SB_RunNativeCleanup( state, s_cleanupDontSend );
  s_cleanupFilter = LUA_NOREF;
  s_cleanupState = NULL;
  if ( filter != LUA_NOREF ) luaL_unref( state, LUA_REGISTRYINDEX, filter );
  return 0;
}

#ifdef CLIENT_DLL
static void HL2SB_CleanupMessage( bf_read &msg )
{
  (void)msg;
  if ( !s_cleanupRunning && !s_cleanupPending ) HL2SB_RunNativeCleanup( L, false );
}
static CUserMessageRegister s_cleanupMessage( "game.CleanUpMap()", HL2SB_CleanupMessage );
#endif

/*
** HL2SB: "ask the engine for this resource once, then remember it" cache, plus a
** bounded one-shot diagnostic printer.
**
** The Nyan Gun only ever hands resource names to the engine at run time (the
** trail's .vmt inside util.SpriteTrail, the waves inside CreateSound, the
** particle system inside ParticleSystems.Precache), so the disk/decode/upload
** cost of each one lands on a *live* throw -- which is the first-second stutter
** the frame analysis saw.  There is no way to move that cost into the map's
** precache phase (the name is not known then), but it can at least be made to
** happen exactly once per name per session instead of on every call: the old
** bindings re-asked the engine every time, and the log shows it
** ("Late precache of nyan/rainbow.vmt", "Direct precache of <wave>").
**
** Both dictionaries are created lazily: a file-scope CUtlDict would run its
** constructor while the DLL is still loading, i.e. before the engine has
** installed its allocator.
*/
static CUtlDict<int, int> *s_pHL2SBPrecached = NULL;
static CUtlDict<int, int> *s_pHL2SBWarned = NULL;

// Returns true the first time this exact name is passed, false afterwards.
// Non-static: game/shared/lua/lparticle_system.cpp shares the same cache.
bool HL2SB_PrecacheOnce (const char *pszName) {
  if ( pszName == NULL || pszName[0] == '\0' )
    return false;

  if ( s_pHL2SBPrecached == NULL )
    s_pHL2SBPrecached = new CUtlDict<int, int>();

  // Bounded: a runaway script must not be able to grow this without limit.
  if ( s_pHL2SBPrecached->Count() >= 512 )
    return false;

  if ( s_pHL2SBPrecached->Find( pszName ) != s_pHL2SBPrecached->InvalidIndex() )
    return false;

  s_pHL2SBPrecached->Insert( pszName, 1 );
  return true;
}

/*
** One log line per distinct key, at most 32 keys per DLL load.  Used on the
** branches that can leave an engine object in a state Lua cannot see (a
** CSoundPatch whose owner entity is gone, a NULL attacker in BlastDamage, a
** colliding entity with no physics object), so that the *next* crash log names
** the path that was live instead of leaving a bare access violation.
** Non-static: game/shared/lua/basescripted.cpp uses it too.
*/
void HL2SB_WarnOnce (const char *pszKey, const char *pszFormat, ...) {
  if ( s_pHL2SBWarned == NULL )
    s_pHL2SBWarned = new CUtlDict<int, int>();

  // HL2SB: this was 32 -- a single session with a few addons burns through
  // that in the first minute, and EVERY later diagnostic (tracer chain,
  // effect templates, ...) is then silently swallowed.  That cost a whole
  // debugging round: "no line in the log" was read as "the code never ran"
  // when it only meant "the one-shot budget was spent".
  if ( s_pHL2SBWarned->Count() >= 256 )
    return;

  if ( s_pHL2SBWarned->Find( pszKey ) != s_pHL2SBWarned->InvalidIndex() )
    return;

  s_pHL2SBWarned->Insert( pszKey, 1 );

  char szBuf[ 320 ];
  va_list args;
  va_start( args, pszFormat );
  Q_vsnprintf( szBuf, sizeof( szBuf ), pszFormat, args );
  va_end( args );

  luasrc_LuaWarnMsgF( "[HL2SB] %s\n", szBuf );
}

/*
** HL2SB: undo a HL2SB_PrecacheOnce() entry.
**
** The one-shot cache is process-lifetime, but a precache can legitimately FAIL
** the first time it is asked: GMod scripts call Sound("HealthKit.Touch") at
** weapon-file load time, which on the server happens before the sound emitter
** system has necessarily read scripts/game_sounds_manifest.txt.  In that window
** CBaseEntity::PrecacheScriptSound() answers 0, the caller falls back to
** treating the sound-script NAME as a raw .wav path (which cannot work), and --
** before this function existed -- the name stayed in the cache forever, so the
** real wave was never registered for the rest of the session and every later
** EmitSound of it was refused by the engine with "SV_StartSound: <wave> not
** precached".  Forgetting the entry lets the next call retry.
*/
void HL2SB_PrecacheForget (const char *pszName) {
  if ( s_pHL2SBPrecached == NULL || pszName == NULL )
    return;

  const int i = s_pHL2SBPrecached->Find( pszName );

  if ( i != s_pHL2SBPrecached->InvalidIndex() )
    s_pHL2SBPrecached->RemoveAt( i );
}

/*
** HL2SB (2026-10-13): drop the WHOLE HL2SB_PrecacheOnce() cache, on every map
** change.  The once-cache is process-scoped, but every registry it gates is
** LEVEL-scoped: the server rebuilds its sound/model precaches on every map
** load, and SV_StartSound then refuses anything the new level never
** registered ("SV_StartSound: weapons/nyan/nyan_loop.wav not precached").
** With the cache surviving the map change, the first level that ever asked
** for a resource was the only one that ever got it -- the nyan gun was
** silent and its trail missing on every map after the first, for the rest
** of the process.  The Lua state is torn down per level anyway
** (luasrc_shutdown), so the cache dies with it.
*/
void HL2SB_PrecacheOnceFlushForNewLevel (void) {
  if ( s_pHL2SBPrecached != NULL )
    s_pHL2SBPrecached->Purge();
}


static int luasrc_UTIL_VecToYaw (lua_State *L) {
  lua_pushnumber(L, UTIL_VecToYaw(luaL_checkvector(L, 1)));
  return 1;
}

static int luasrc_UTIL_VecToPitch (lua_State *L) {
  lua_pushnumber(L, UTIL_VecToPitch(luaL_checkvector(L, 1)));
  return 1;
}

static int luasrc_UTIL_YawToVector (lua_State *L) {
  Vector v = UTIL_YawToVector(luaL_checknumber(L, 1));
  lua_pushvector(L, v);
  return 1;
}

static int luasrc_SharedRandomFloat (lua_State *L) {
  lua_pushnumber(L, SharedRandomFloat(luaL_checkstring(L, 1), luaL_checknumber(L, 2), luaL_checknumber(L, 3), luaL_optint(L, 4, 0)));
  return 1;
}

static int luasrc_SharedRandomInt (lua_State *L) {
  lua_pushinteger(L, SharedRandomInt(luaL_checkstring(L, 1), luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_optint(L, 4, 0)));
  return 1;
}

static int luasrc_SharedRandomVector (lua_State *L) {
  lua_pushvector(L, SharedRandomVector(luaL_checkstring(L, 1), luaL_checknumber(L, 2), luaL_checknumber(L, 3), luaL_optint(L, 4, 0)));
  return 1;
}

static int luasrc_SharedRandomAngle (lua_State *L) {
  lua_pushangle(L, SharedRandomAngle(luaL_checkstring(L, 1), luaL_checknumber(L, 2), luaL_checknumber(L, 3), luaL_optint(L, 4, 0)));
  return 1;
}

//-----------------------------------------------------------------------------
// Trace filters can omit a single entity, match a list, or ask a Lua callback
// whether each candidate should be hit.
//-----------------------------------------------------------------------------
bool HL2SB_IsEntityUserdata( lua_State *L, int index );

class CLuaTraceFilter : public ITraceFilter
{
public:
	CLuaTraceFilter( void ) { m_L = NULL; m_nRef = LUA_NOREF; m_nType = LUA_TNIL; m_pFilterEntity = NULL; m_nCollisionGroup = COLLISION_GROUP_NONE; m_bIgnoreWorld = false; m_bWhitelist = false; m_bHitClientOnly = true; }
	~CLuaTraceFilter() { Release(); }

	void Setup( lua_State *pL, int nIndex, IHandleEntity *pFilterEntity, int nCollisionGroup, bool bAllowClassNames = true )
	{
		Release();

		m_L = pL;
		m_pFilterEntity = pFilterEntity;
		m_nCollisionGroup = nCollisionGroup;
		m_nType = lua_type( pL, nIndex );

		if ( m_nType == LUA_TFUNCTION )
		{
			lua_pushvalue( pL, nIndex );
			m_nRef = luaL_ref( pL, LUA_REGISTRYINDEX );
		}
		else if ( m_nType == LUA_TTABLE )
		{
			// Lua traces accept a sequence of entity handles and exact class names.
			lua_pushvalue( pL, nIndex );
			for ( int i = 1; ; ++i )
			{
				lua_rawgeti( pL, -1, i );
				const bool bClassName = bAllowClassNames && lua_type( pL, -1 ) == LUA_TSTRING;
				const bool bEntity = HL2SB_IsEntityUserdata( pL, -1 );
				CBaseEntity *pValue = bEntity ? lua_toentity( pL, -1 ) : NULL;
				if ( pValue != NULL )
					m_ignoreList.AddToTail( pValue );
				else if ( bClassName )
					m_classList.AddToTail( CUtlString( lua_tostring( pL, -1 ) ) );
				lua_pop( pL, 1 );
				if ( !bClassName && ( bAllowClassNames ? !bEntity : pValue == NULL ) )
					break;
			}

			lua_pop( pL, 1 );
		}
	}

	void SetIgnoreWorld( bool bIgnoreWorld ) { m_bIgnoreWorld = bIgnoreWorld; }
	void SetWhitelist( bool whitelist )
	{
		m_bWhitelist = whitelist;
	}
	void SetHitClientOnly( bool bHitClientOnly ) { m_bHitClientOnly = bHitClientOnly; }

	void Release( void )
	{
		if ( m_L != NULL && m_nRef != LUA_NOREF )
			luaL_unref( m_L, LUA_REGISTRYINDEX, m_nRef );

		m_L = NULL;
		m_nRef = LUA_NOREF;
		m_nType = LUA_TNIL;
		m_ignoreList.RemoveAll();
		m_classList.RemoveAll();
		m_bIgnoreWorld = false;
		m_bWhitelist = false;
		m_bHitClientOnly = true;
	}

	virtual TraceType_t GetTraceType( void ) const { return m_bIgnoreWorld ? TRACE_ENTITIES_ONLY : TRACE_EVERYTHING; }

	virtual bool ShouldHitEntity( IHandleEntity *pHandleEntity, int contentsMask )
	{
		if ( m_bIgnoreWorld )
		{
			CBaseEntity *pEnt = EntityFromEntityHandle( pHandleEntity );
			if ( pEnt != NULL && pEnt->IsWorld() )
				return false;
		}

		if ( !StandardFilterRules( pHandleEntity, contentsMask ) )
			return false;

		if ( m_L == NULL )
			return true;

		CBaseEntity *pEntity = EntityFromEntityHandle( pHandleEntity );
		if ( pEntity == NULL )
			return false;
#ifdef CLIENT_DLL
		if ( !m_bHitClientOnly && pEntity->entindex() < 0 )
			return false;
#endif

		if ( !pEntity->ShouldCollide( m_nCollisionGroup, contentsMask ) )
			return false;

		if ( g_pGameRules && !g_pGameRules->ShouldCollide( m_nCollisionGroup, pEntity->GetCollisionGroup() ) )
			return false;

		// A single Lua entity has the same identity-only semantics as a
		// one-element list. Native pass filters also skip the owner and owned entities.
		bool listed = m_pFilterEntity == pHandleEntity;
		if ( m_ignoreList.Count() > 0 )
		{
			for ( int i = 0; i < m_ignoreList.Count(); ++i )
			{
				if ( m_ignoreList[ i ] == pEntity )
				{
					listed = true;
					break;
				}
			}
		}
		for ( int i = 0; !listed && i < m_classList.Count(); ++i )
			listed = Q_strcmp( m_classList[i].Get(), pEntity->GetClassname() ) == 0;
		if ( m_bWhitelist )
			return listed;
		if ( listed )
			return false;

		if ( m_nType != LUA_TFUNCTION )
			return true;

		const int nTop = lua_gettop( m_L );

		lua_getref( m_L, m_nRef );					// [function]
		lua_pushvalue( m_L, -1 );					// [function][function]
		CBaseEntity::PushLuaInstanceSafe( m_L, pEntity );

		bool bHit = false;

		if ( luasrc_pcall( m_L, 1, 1, 0 ) == 0 && lua_isboolean( m_L, -1 ) )
			bHit = lua_toboolean( m_L, -1 ) != 0;

		lua_settop( m_L, nTop );
		return bHit;
	}

private:
	lua_State				*m_L;
	int						 m_nRef;
	int						 m_nType;
	IHandleEntity			*m_pFilterEntity;
	int						 m_nCollisionGroup;
	bool					 m_bIgnoreWorld;
	bool                     m_bWhitelist;
	bool                     m_bHitClientOnly;
	CUtlVector< EHANDLE > m_ignoreList;
	CUtlVector< CUtlString > m_classList;
};

//-----------------------------------------------------------------------------
// Table-form traces use these settings; legacy positional overloads remain available.
//-----------------------------------------------------------------------------
static void luasrc_TraceArgsFromTable (lua_State *L, Vector *pStart, Vector *pEnd, Vector *pMins, Vector *pMaxs,
                                        int *pMask, int *pCollisionGroup, CLuaTraceFilter &luaFilter)
{
  *pStart = vec3_origin;
  *pEnd = vec3_origin;
  if ( pMins ) *pMins = vec3_origin;
  if ( pMaxs ) *pMaxs = vec3_origin;
  // Default to solid geometry. Callers can opt in to debris and hitboxes
  // by supplying a mask that includes them.
  *pMask = MASK_SOLID;
  *pCollisionGroup = COLLISION_GROUP_NONE;

  lua_getfield( L, 1, "start" );
  if ( !lua_isnoneornil( L, -1 ) ) *pStart = luaL_checkvector( L, -1 );
  lua_pop( L, 1 );

  lua_getfield( L, 1, "endpos" );
  if ( !lua_isnoneornil( L, -1 ) ) *pEnd = luaL_checkvector( L, -1 );
  lua_pop( L, 1 );

  if ( pMins )
  {
    lua_getfield( L, 1, "mins" );
    if ( !lua_isnoneornil( L, -1 ) ) *pMins = luaL_checkvector( L, -1 );
    lua_pop( L, 1 );
  }

  if ( pMaxs )
  {
    lua_getfield( L, 1, "maxs" );
    if ( !lua_isnoneornil( L, -1 ) ) *pMaxs = luaL_checkvector( L, -1 );
    lua_pop( L, 1 );
  }

  lua_getfield( L, 1, "mask" );
  if ( lua_isnumber( L, -1 ) ) *pMask = (int)lua_tointeger( L, -1 );
  lua_pop( L, 1 );

  lua_getfield( L, 1, "collisiongroup" );
  if ( lua_isnumber( L, -1 ) ) *pCollisionGroup = (int)lua_tointeger( L, -1 );
  lua_pop( L, 1 );

  bool bIgnoreWorld = false;
  lua_getfield( L, 1, "ignoreworld" );
  if ( !lua_isnil( L, -1 ) ) bIgnoreWorld = lua_toboolean( L, -1 ) != 0;
  lua_pop( L, 1 );

  // `filter` is read LAST: the Lua filter below wants the collision group.
  lua_getfield( L, 1, "whitelist" );
  const bool whitelist = lua_toboolean( L, -1 ) != 0;
  lua_pop( L, 1 );

  lua_getfield( L, 1, "filter" );

  CBaseEntity *pFilterEntity = HL2SB_IsEntityUserdata( L, -1 ) ? lua_toentity( L, -1 ) : NULL;
  luaFilter.Setup( L, -1, pFilterEntity, *pCollisionGroup );
  luaFilter.SetIgnoreWorld( bIgnoreWorld );
  luaFilter.SetWhitelist( whitelist );
  lua_pop( L, 1 );
#ifdef CLIENT_DLL
  lua_getfield( L, 1, "hitclientonly" );
  luaFilter.SetHitClientOnly( lua_toboolean( L, -1 ) != 0 );
  lua_pop( L, 1 );
#endif
}

// Table-form traces return a mutable TraceResult. Reuse a supplied output
// table so callers retain its identity and any fields they added.
static void luasrc_PushTraceOutput( lua_State *L, const CGameTrace &trace )
{
  lua_getfield( L, 1, "output" );
  if ( !lua_istable( L, -1 ) )
  {
    lua_pop( L, 1 );
    lua_newtable( L );
  }
  lua_writetraceresult( L, lua_gettop( L ), trace );
}

static int luasrc_UTIL_TraceLine (lua_State *L) {
  HL2SB_FrameStatsCatScope fcScope( HL2SB_FCAT_UTIL_TRACE );
  if ( lua_istable( L, 1 ) ) {
    Vector vecStart, vecEnd;
    int nMask, nCollisionGroup;
    CGameTrace trace;
    CLuaTraceFilter luaFilter;
    luasrc_TraceArgsFromTable( L, &vecStart, &vecEnd, NULL, NULL, &nMask, &nCollisionGroup, luaFilter );
    // Line traces test studio hitboxes even when the specified mask omits them.
    UTIL_TraceLine( vecStart, vecEnd, nMask | CONTENTS_HITBOX, &luaFilter, &trace );

    luaFilter.Release();

    luasrc_PushTraceOutput( L, trace );
    return 1;
  }

  UTIL_TraceLine(luaL_checkvector(L, 1), luaL_checkvector(L, 2), luaL_checkint(L, 3), lua_toentity(L, 4), luaL_checkint(L, 5), &luaL_checktrace(L, 6));
  return 0;
}

static int luasrc_UTIL_TraceHull (lua_State *L) {
  if ( lua_istable( L, 1 ) ) {
    Vector vecStart, vecEnd, vecMins, vecMaxs;
    int nMask, nCollisionGroup;
    CGameTrace trace;
    CLuaTraceFilter luaFilter;
    luasrc_TraceArgsFromTable( L, &vecStart, &vecEnd, &vecMins, &vecMaxs, &nMask, &nCollisionGroup, luaFilter );
    UTIL_TraceHull( vecStart, vecEnd, vecMins, vecMaxs, nMask, &luaFilter, &trace );

    luaFilter.Release();

    luasrc_PushTraceOutput( L, trace );
    return 1;
  }

  UTIL_TraceHull(luaL_checkvector(L, 1), luaL_checkvector(L, 2), luaL_checkvector(L, 3), luaL_checkvector(L, 4), luaL_checkint(L, 5), luaL_checkentity(L, 6), luaL_checkint(L, 7), &luaL_checktrace(L, 8));
  return 0;
}

static int luasrc_UTIL_TraceEntity (lua_State *L) {
  // Sweep the entity without rotating its collision bounds.
  if ( lua_istable( L, 1 ) )
  {
    CBaseEntity *pEntity = luaL_checkentity( L, 2 );
    Vector vecStart, vecEnd;
    int nMask, nCollisionGroup;
    CGameTrace trace;
    CLuaTraceFilter luaFilter;
    luasrc_TraceArgsFromTable( L, &vecStart, &vecEnd, NULL, NULL, &nMask, &nCollisionGroup, luaFilter );
    enginetrace->SweepCollideable( pEntity->CollisionProp(), vecStart, vecEnd, vec3_angle, nMask, &luaFilter, &trace );

    luaFilter.Release();

    luasrc_PushTraceOutput( L, trace );
    return 1;
  }

  UTIL_TraceEntity(luaL_checkentity(L, 1), luaL_checkvector(L, 2), luaL_checkvector(L, 3), luaL_checkint(L, 4), lua_toentity(L, 5), luaL_checkint(L, 6), &luaL_checktrace(L, 7));
  return 0;
}

static int luasrc_UTIL_EntityHasMatchingRootParent (lua_State *L) {
  lua_pushboolean(L, UTIL_EntityHasMatchingRootParent(luaL_checkentity(L, 1), luaL_checkentity(L, 2)));
  return 1;
}

static int luasrc_UTIL_PointContents (lua_State *L) {
  lua_pushinteger(L, UTIL_PointContents(luaL_checkvector(L, 1)));
  return 1;
}

static int luasrc_UTIL_TraceModel (lua_State *L) {
  UTIL_TraceModel(luaL_checkvector(L, 1), luaL_checkvector(L, 2), luaL_checkvector(L, 3), luaL_checkvector(L, 4), luaL_checkentity(L, 5), luaL_checkint(L, 6), &luaL_checktrace(L, 7));
  return 0;
}

/*
** HL2SB GMod compat: util.ParticleTracer( name, startPos, endPos, doWhiz ).
** GMod's 4-arg signature -- entity/attachment routing lives in the Ex variant
** below.  (The first cut exposed the C++ UTIL_ParticleTracer's 6-arg order
** here, so a script's `doWhiz = true` landed in the entIndex slot.)
** The 4-arg form never uses an attachment: pass TRACER_DONT_USE_ATTACHMENT so
** the dispatch does not carry a bogus TRACER_FLAG_USEATTACHMENT.
*/
static int luasrc_UTIL_ParticleTracer (lua_State *L) {
  UTIL_ParticleTracer(luaL_checkstring(L, 1), luaL_checkvector(L, 2), luaL_checkvector(L, 3), 0, TRACER_DONT_USE_ATTACHMENT, luaL_optboolean(L, 4, 0));
  return 0;
}

/*
** HL2SB GMod compat: util.ParticleTracerEx( name, startPos, endPos, doWhiz,
** entityIndex, attachmentIndex ) -- GMod's expanded variant, the signature the
** old binding above used to answer under the plain ParticleTracer name.
*/
static int luasrc_UTIL_ParticleTracerEx (lua_State *L) {
  UTIL_ParticleTracer(luaL_checkstring(L, 1), luaL_checkvector(L, 2), luaL_checkvector(L, 3), luaL_optint(L, 5, 0), luaL_optint(L, 6, 0), luaL_optboolean(L, 4, 0));
  return 0;
}

static int luasrc_UTIL_Tracer (lua_State *L) {
  UTIL_Tracer(luaL_checkvector(L, 1), luaL_checkvector(L, 2), luaL_optint(L, 3, 0), luaL_optint(L, 4, -1), luaL_optnumber(L, 5, 0), luaL_optboolean(L, 6, 0), luaL_optstring(L, 7, 0), luaL_optint(L, 8, 0));
  return 0;
}

static int luasrc_UTIL_BloodDrips (lua_State *L) {
  UTIL_BloodDrips(luaL_checkvector(L, 1), luaL_checkvector(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4));
  return 0;
}

static int luasrc_UTIL_IsLowViolence (lua_State *L) {
  lua_pushboolean(L, UTIL_IsLowViolence());
  return 1;
}

static int luasrc_UTIL_ShouldShowBlood (lua_State *L) {
  lua_pushboolean(L, UTIL_ShouldShowBlood(luaL_checkint(L, 1)));
  return 1;
}

static int luasrc_UTIL_BloodImpact (lua_State *L) {
  UTIL_BloodImpact(luaL_checkvector(L, 1), luaL_checkvector(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4));
  return 0;
}

static int luasrc_UTIL_BloodDecalTrace (lua_State *L) {
  UTIL_BloodDecalTrace(&luaL_checktrace(L, 1), luaL_checkint(L, 2));
  return 0;
}

static int luasrc_UTIL_DecalTrace (lua_State *L) {
  UTIL_DecalTrace(&luaL_checktrace(L, 1), luaL_checkstring(L, 2));
  return 0;
}

static int luasrc_UTIL_DecalMaterial (lua_State *L) {
  const char *name = luaL_checkstring(L, 1);
  if ((unsigned char)name[0] <= ' ')
    return 0;
  const char *material = GetDecalMaterialForName(name);
  if (!material || !material[0])
    return 0;
  lua_pushstring(L, material);
  return 1;
}

#ifdef CLIENT_DLL
static IHL2SBMaterialDecals *s_MaterialDecals;
static IOPGMDecalRemoval *s_OPGMDecalRemoval;

void HL2SB_MaterialDecalConnect( CreateInterfaceFn factory )
{
  s_MaterialDecals = static_cast<IHL2SBMaterialDecals *>(factory(HL2SB_MATERIAL_DECALS_VERSION, NULL));
  s_OPGMDecalRemoval = static_cast<IOPGMDecalRemoval *>(factory(OPGM_DECAL_REMOVAL_VERSION, NULL));
}

static int OPGM_UtilRemoveDecalsAt( lua_State *L )
{
  const Vector position = luaL_checkvector( L, 1 );
  const float distance = (float)luaL_checknumber( L, 2 );
  const int limit = luaL_optint( L, 3, 0 );
  const bool permanent = lua_toboolean( L, 4 ) != 0;
  const int count = s_OPGMDecalRemoval && position.IsValid() && IsFinite( distance )
      ? s_OPGMDecalRemoval->RemoveDecalsAt( position, distance, limit, permanent ) : 0;
  lua_pushinteger( L, count );
  return 1;
}

static int luasrc_UTIL_DecalEx (lua_State *L) {
  IMaterial *material = luaL_checkmaterial(L, 1);
  Vector position = luaL_checkvector(L, 3);
  Vector normal = luaL_checkvector(L, 4);
  Color color = lua_istable(L, 5) ? lua_tocolor(L, 5) : Color(255, 0, 255, 255);
  const color32 rgba = { (byte)color.r(), (byte)color.g(), (byte)color.b(), (byte)color.a() };
  float width = (float)luaL_checknumber(L, 6);
  float height = (float)luaL_checknumber(L, 7);
  CBaseEntity *entity = lua_toentity(L, 2);
  if (!s_MaterialDecals || !entity || !entity->GetModel() || !material || material->IsErrorMaterial() ||
      !position.IsValid() || !normal.IsValid() || normal.IsZero() ||
      !IsFinite(width) || !IsFinite(height) || width <= 0 || height <= 0)
    return 0;

  MDLCACHE_CRITICAL_SECTION();
  if (entity->IsWorld()) {
    // Static props appear as world hits with a one-based hitbox number.
    trace_t trace;
    UTIL_TraceLine(position - normal, position + normal * 10.0f, MASK_SOLID, NULL, COLLISION_GROUP_NONE, &trace);
    if (trace.DidHitWorld() && trace.hitbox > 0 && staticpropmgr) {
      ICollideable *prop = staticpropmgr->GetStaticPropByIndex(trace.hitbox - 1);
      IClientUnknown *unknown = prop ? prop->GetIClientUnknown() : NULL;
      if (unknown)
        s_MaterialDecals->ProjectMaterialDecal(material, unknown->GetClientRenderable(), 0, position, normal, rgba, width, height);
    }
  } else if (modelinfo->GetModelType(entity->GetModel()) == mod_brush) {
    matrix3x4_t transform;
    AngleMatrix(entity->GetAbsAngles(), entity->GetAbsOrigin(), transform);
    Vector localPosition, localNormal;
    VectorITransform(position, transform, localPosition);
    VectorIRotate(normal, transform, localNormal);
    position = localPosition;
    normal = localNormal;
  }
  s_MaterialDecals->ProjectMaterialDecal(material, entity->GetClientRenderable(), entity->entindex(), position, normal, rgba, width, height);
  return 0;
}
#endif

static int luasrc_UTIL_Decal (lua_State *L) {
  const char *pszDecal = luaL_checkstring( L, 1 );
  if ( (unsigned char)pszDecal[0] <= ' ' )
    return 0;

  int nDecal = decalsystem->GetDecalIndexForName( pszDecal );
  if ( nDecal < 0 )
    return 0;

  Vector vecStart = luaL_checkvector( L, 2 );
  Vector vecEnd = luaL_checkvector( L, 3 );
  CLuaTraceFilter filter;
  CBaseEntity *pFilterEntity = lua_isnoneornil( L, 4 ) ? NULL : lua_toentity( L, 4 );
  if ( pFilterEntity || lua_istable( L, 4 ) )
    filter.Setup( L, 4, pFilterEntity, COLLISION_GROUP_NONE, false );

  CGameTrace trace;
  UTIL_TraceLine( vecStart, vecEnd, MASK_SOLID, &filter, &trace );
  if ( trace.fraction == 1.0f || !trace.m_pEnt )
    return 0;

  // Lua decals are broadcast even when the caller is predicting an effect.
  CBroadcastRecipientFilter recipients;
  recipients.SetIgnorePredictionCull( true );
  te->Decal( recipients, 0.0f, &trace.endpos, &trace.startpos,
             trace.GetEntityIndex(), trace.hitbox, nDecal );
  return 0;
}

static int luasrc_UTIL_IsSpaceEmpty (lua_State *L) {
  lua_pushboolean(L, UTIL_IsSpaceEmpty(luaL_checkentity(L, 1), luaL_checkvector(L, 2), luaL_checkvector(L, 3)));
  return 1;
}

static int luasrc_UTIL_PlayerByIndex (lua_State *L) {
  lua_pushplayer(L, UTIL_PlayerByIndex(luaL_checkint(L, 1)));
  return 1;
}


// HL2SB GMod SWEP compat: stock SWEP Initialize calls util.PrecacheSound.
//
// HL2SB: script-sound names must go through PrecacheScriptSound(), because that
// is the table the server's SV_StartSound validation checks, and the raw-wave
// path has to be idempotent: CBaseEntity::PrecacheSound() warns
// ("Direct precache of %s", SoundEmitterSystem.cpp:1494) every time it is called
// outside the precache phase, and a weapon that is re-created (every pickup,
// every map reload) ran this on each spawn.
#ifndef CLIENT_DLL
bool HL2SB_PrecacheLuaSoundFile( const char *soundName );
#endif

static int luasrc_util_PrecacheSound (lua_State *L) {
  const char *pszName = luaL_checkstring(L, 1);
  if ( !*pszName )
    return 0;

#ifndef CLIENT_DLL
  if ( HL2SB_PrecacheLuaSoundFile( pszName ) )
    return 0;
#endif

  // HL2SB: ask once per name per session (see HL2SB_PrecacheOnce).
  if ( !HL2SB_PrecacheOnce( pszName ) )
    return 0;

  if ( CBaseEntity::PrecacheScriptSound( pszName ) <= 0
       && !enginesound->IsSoundPrecached( pszName ) ) {
    // Neither the sound script nor the raw wave registered.  Most often the
    // script tables are not loaded yet (a weapon script runs this at load time);
    // forget the entry so a later map load can retry instead of leaving the
    // sound permanently unregistered for the whole process.
    HL2SB_PrecacheForget( pszName );
    CBaseEntity::PrecacheSound( pszName );
  }
  return 0;
}

static const model_t *OPGM_UtilLoadStudioModel( const char *pName );

static int luasrc_util_PrecacheModel (lua_State *L) {
  OPGM_UtilLoadStudioModel( luaL_checkstring( L, 1 ) );
  return 0;
}

// Both realms load the studio model and extract the same LOD and skin batches.
static int luasrc_util_GetModelMeshes( lua_State *L ) {
  const char *name = luaL_checkstring( L, 1 );
  int lod = luaL_optint( L, 2, 0 );
  int body = 0;
  const char *bodygroups = NULL;
  if ( lua_type( L, 3 ) == LUA_TSTRING ) bodygroups = lua_tostring( L, 3 );
  else body = luaL_optint( L, 3, 0 );
  int skin = luaL_optint( L, 4, 0 );
  if ( !mdlcache || !g_pStudioRender || !OPGM_UtilLoadStudioModel( name ) ) {
    lua_pushnil( L );
    return 1;
  }
  MDLHandle_t handle = mdlcache->FindMDL( name );
  if ( handle == MDLHANDLE_INVALID ) { lua_pushnil( L ); return 1; }
  studiohdr_t *hdr = mdlcache->GetStudioHdr( handle );
  studiohwdata_t *hardware = mdlcache->GetHardwareData( handle );
  if ( !hdr || mdlcache->IsErrorModel( handle ) || !hardware || hdr->numbones < 0 || hdr->numbones > MAXSTUDIOBONES || hdr->numskinref <= 0 || hdr->numskinfamilies <= 0 ) {
    mdlcache->Release( handle ); lua_pushnil( L ); return 1;
  }
  if ( bodygroups ) {
    for ( int i = 0; i < hdr->numbodyparts && bodygroups[i]; ++i ) {
      const char c = bodygroups[i];
      int n = 0;
      if ( c >= '0' && c <= '9' ) n = c - '0';
      else if ( c >= 'a' && c <= 'z' ) n = c - 'a' + 10;
      else if ( c >= 'A' && c <= 'Z' ) n = c - 'A' + 10;
      const mstudiobodyparts_t *part = hdr->pBodypart( i );
      if ( part->nummodels > 0 ) body += ( n % part->nummodels ) * part->base;
    }
  }
  // The studio renderer divides by each bodypart's base and dereferences its
  // selected model and vertex data. Validate them before entering it.
  body = MAX( 0, body );
  const vertexFileHeader_t *vertices = mdlcache->GetVertexData( handle );
  if ( !vertices || !vertices->GetVertexData() ) {
    mdlcache->Release( handle ); lua_pushnil( L ); return 1;
  }
  const bool hasTangents = vertices->GetTangentData() != NULL;
  for ( int i = 0; i < hdr->numbodyparts; ++i ) {
    const mstudiobodyparts_t *part = hdr->pBodypart( i );
    if ( part->base <= 0 || part->nummodels <= 0 ) {
      mdlcache->Release( handle ); lua_pushnil( L ); return 1;
    }
  }
  DrawModelInfo_t info = {};
  info.m_pStudioHdr = hdr;
  info.m_pHardwareData = hardware;
  info.m_Body = body;
  info.m_Skin = MAX( 0, skin );
  info.m_Lod = MAX( 0, lod );
  matrix3x4_t bones[MAXSTUDIOBONES];
  for ( int i = 0; i < MAXSTUDIOBONES; ++i ) SetIdentityMatrix( bones[i] );
  GetTriangles_Output_t output;
  g_pStudioRender->GetTriangles( info, bones, output );
  lua_createtable( L, output.m_MaterialBatches.Count(), 0 );
  for ( int m = 0; m < output.m_MaterialBatches.Count(); ++m ) {
    const GetTriangles_MaterialBatch_t &batch = output.m_MaterialBatches[m];
    lua_createtable( L, 0, 3 );
    lua_pushstring( L, batch.m_pMaterial ? batch.m_pMaterial->GetName() : "" ); lua_setfield( L, -2, "material" );
    lua_createtable( L, batch.m_Verts.Count(), 0 );
    for ( int v = 0; v < batch.m_Verts.Count(); ++v ) {
      const GetTriangles_Vertex_t &vertex = batch.m_Verts[v];
      lua_createtable( L, 0, 7 );
      lua_pushvector( L, vertex.m_Position ); lua_setfield( L, -2, "pos" );
      lua_pushvector( L, vertex.m_Normal ); lua_setfield( L, -2, "normal" );
      lua_pushnumber( L, vertex.m_TexCoord.x ); lua_setfield( L, -2, "u" );
      lua_pushnumber( L, vertex.m_TexCoord.y ); lua_setfield( L, -2, "v" );
      Vector4D tangent( 0, 0, 0, 0 );
      if ( hasTangents ) tangent = vertex.m_TangentS;
      lua_pushvector( L, Vector( tangent.x, tangent.y, tangent.z ) ); lua_setfield( L, -2, "tangent" );
      lua_createtable( L, 4, 0 );
      for ( int j = 0; j < 4; ++j ) {
        lua_pushnumber( L, tangent[j] ); lua_rawseti( L, -2, j + 1 );
      }
      lua_setfield( L, -2, "userdata" );
      lua_createtable( L, vertex.m_NumBones, 0 );
      for ( int b = 0; b < vertex.m_NumBones && b < 4; ++b ) {
        lua_createtable( L, 0, 2 );
        lua_pushinteger( L, vertex.m_BoneIndex[b] ); lua_setfield( L, -2, "bone" );
        lua_pushnumber( L, vertex.m_BoneWeight[b] ); lua_setfield( L, -2, "weight" );
        lua_rawseti( L, -2, b + 1 );
      }
      lua_setfield( L, -2, "weights" );
      lua_rawseti( L, -2, v + 1 );
    }
    lua_pushvalue( L, -1 ); lua_setfield( L, -3, "verticies" );
    lua_createtable( L, batch.m_TriListIndices.Count(), 0 );
    for ( int i = 0; i < batch.m_TriListIndices.Count(); ++i ) {
      const int index = batch.m_TriListIndices[i];
      if ( index < 0 || index >= batch.m_Verts.Count() ) continue;
      lua_rawgeti( L, -2, index + 1 ); lua_rawseti( L, -2, i + 1 );
    }
    lua_setfield( L, -3, "triangles" );
    lua_pop( L, 1 );
    lua_rawseti( L, -2, m + 1 );
  }
  lua_createtable( L, hdr->numbones, 0 );
  for ( int i = 0; i < hdr->numbones; ++i ) {
    mstudiobone_t *bone = hdr->pBone( i );
    lua_createtable( L, 0, 2 );
    lua_pushinteger( L, bone->parent ); lua_setfield( L, -2, "parent" );
    lua_pushvmatrix( L, VMatrix( bone->poseToBone ) ); lua_setfield( L, -2, "matrix" );
    lua_rawseti( L, -2, i );
  }
  mdlcache->Release( handle );
  return 2;
}

// Model info is loaded on demand in both realms.
static int luasrc_util_GetModelInfo (lua_State *L) {
  const char *pszName = luaL_checkstring(L, 1);

  // wiki: "This function will silently fail if used on models with following
  // strings in them" -- animation/library models carry no useful info.
  static const char *const s_pGetModelInfoBlock[] = {
    "_shared", "_anims", "_gestures", "_anim", "_postures", "_gst",
    "_pst", "_shd", "_ss", "_anm", "_include"
  };
  for ( int i = 0; i < ARRAYSIZE( s_pGetModelInfoBlock ); i++ ) {
    if ( strstr( pszName, s_pGetModelInfoBlock[ i ] ) != NULL ) {
      lua_pushnil( L );
      return 1;
    }
  }

  const model_t *pModel = OPGM_UtilLoadStudioModel( pszName );
  if ( pModel == NULL )
  {
    lua_pushnil( L );
    return 1;
  }

  const studiohdr_t *pHdr = modelinfo->GetStudiomodel( pModel );
  int nSkins = ( pHdr != NULL ) ? pHdr->numskinfamilies : 1;
  if ( nSkins < 1 )
    nSkins = 1;

  lua_newtable( L );
  lua_pushstring( L, "SkinCount" );
  lua_pushinteger( L, nSkins );
  lua_rawset( L, -3 );
  lua_pushstring( L, "ModelName" );
  // wiki: "as embedded in the model file itself"
  lua_pushstring( L, ( pHdr != NULL && pHdr->name[ 0 ] ) ? pHdr->name : pszName );
  lua_rawset( L, -3 );

  // vcollide: the .phy keyvalues text (ModelInfo.KeyValues).
  vcollide_t *pCollide = modelinfo->GetVCollide( modelinfo->GetModelIndex( pszName ) );
  lua_pushstring( L, "KeyValues" );
  lua_pushstring( L, ( pCollide != NULL && pCollide->pKeyValues != NULL ) ? pCollide->pKeyValues : "" );
  lua_rawset( L, -3 );
  lua_pushstring( L, "ModelKeyValues" );
  lua_pushstring( L, ( pHdr != NULL && pHdr->KeyValueText() != NULL ) ? pHdr->KeyValueText() : "" );
  lua_rawset( L, -3 );

  if ( pHdr != NULL ) {
    lua_pushstring( L, "MeshCount" );         lua_pushinteger( L, pHdr->numbodyparts );   lua_rawset( L, -3 );
    lua_pushstring( L, "BoneCount" );         lua_pushinteger( L, pHdr->numbones );       lua_rawset( L, -3 );
    lua_pushstring( L, "MaterialCount" );     lua_pushinteger( L, pHdr->numtextures );    lua_rawset( L, -3 );
    lua_pushstring( L, "SequenceCount" );     lua_pushinteger( L, pHdr->numlocalseq );         lua_rawset( L, -3 );
    lua_pushstring( L, "AttachmentCount" );   lua_pushinteger( L, pHdr->numlocalattachments ); lua_rawset( L, -3 );
    lua_pushstring( L, "Flags" );             lua_pushinteger( L, pHdr->flags );          lua_rawset( L, -3 );
    lua_pushstring( L, "StaticProp" );        lua_pushboolean( L, ( pHdr->flags & STUDIOHDR_FLAGS_STATIC_PROP ) != 0 ); lua_rawset( L, -3 );
    lua_pushstring( L, "Version" );           lua_pushinteger( L, pHdr->version );        lua_rawset( L, -3 );
    lua_pushstring( L, "Checksum" );          lua_pushinteger( L, pHdr->checksum );       lua_rawset( L, -3 );
    lua_pushstring( L, "SurfacePropName" );   lua_pushstring( L, pHdr->pszSurfaceProp() ); lua_rawset( L, -3 );
    lua_pushstring( L, "IncludeModelCount" ); lua_pushinteger( L, pHdr->numincludemodels ); lua_rawset( L, -3 );

    lua_pushstring( L, "EyePosition" );    lua_pushvector( L, pHdr->eyeposition );    lua_rawset( L, -3 );
    lua_pushstring( L, "IllumPosition" );  lua_pushvector( L, pHdr->illumposition );  lua_rawset( L, -3 );
    lua_pushstring( L, "HullMin" );        lua_pushvector( L, pHdr->hull_min );       lua_rawset( L, -3 );
    lua_pushstring( L, "HullMax" );        lua_pushvector( L, pHdr->hull_max );       lua_rawset( L, -3 );

    // attachments: Name / Bone / Offset
    lua_pushstring( L, "Attachments" );
    lua_newtable( L );
    for ( int i = 0; i < pHdr->numlocalattachments; i++ ) {
      const mstudioattachment_t *pAtt = pHdr->pLocalAttachment( i );
      lua_newtable( L );
      lua_pushstring( L, "Name" );   lua_pushstring( L, pAtt->pszName() ); lua_rawset( L, -3 );
      lua_pushstring( L, "Bone" );   lua_pushinteger( L, pAtt->localbone ); lua_rawset( L, -3 );
      Vector vecAttPos( pAtt->local.m_flMatVal[0][3], pAtt->local.m_flMatVal[1][3], pAtt->local.m_flMatVal[2][3] );
      lua_pushstring( L, "Offset" ); lua_pushvector( L, vecAttPos );        lua_rawset( L, -3 );
      lua_rawseti( L, -2, i + 1 );
    }
    lua_rawset( L, -3 );

    // bones: Name / Parent / Flags / Position / SurfacePropName
    lua_pushstring( L, "Bones" );
    lua_newtable( L );
    for ( int i = 0; i < pHdr->numbones; i++ ) {
      const mstudiobone_t *pBone = pHdr->pBone( i );
      lua_newtable( L );
      lua_pushstring( L, "Name" );            lua_pushstring( L, pBone->pszName() );          lua_rawset( L, -3 );
      lua_pushstring( L, "Parent" );          lua_pushinteger( L, pBone->parent );            lua_rawset( L, -3 );
      lua_pushstring( L, "Flags" );           lua_pushinteger( L, pBone->flags );             lua_rawset( L, -3 );
      lua_pushstring( L, "Position" );        lua_pushvector( L, pBone->pos );                lua_rawset( L, -3 );
      lua_pushstring( L, "SurfacePropName" ); lua_pushstring( L, pBone->pszSurfaceProp() );   lua_rawset( L, -3 );
      lua_rawseti( L, -2, i + 1 );
    }
    lua_rawset( L, -3 );

    // sequences: Name / Activity / ActivityID
    lua_pushstring( L, "Sequences" );
    lua_newtable( L );
    for ( int i = 0; i < pHdr->numlocalseq; i++ ) {
      const mstudioseqdesc_t *pSeq = pHdr->pLocalSeqdesc( i );
      lua_newtable( L );
      lua_pushstring( L, "Name" );       lua_pushstring( L, pSeq->pszLabel() ); lua_rawset( L, -3 );
      lua_pushstring( L, "ActivityID" ); lua_pushinteger( L, pSeq->activity ); lua_rawset( L, -3 );
      const char *pActivity = ActivityList_NameForIndex( pSeq->activity );
      lua_pushstring( L, "Activity" );   lua_pushstring( L, pActivity ? pActivity : "" ); lua_rawset( L, -3 );
      lua_rawseti( L, -2, i + 1 );
    }
    lua_rawset( L, -3 );

    // materials across the model's textures
    lua_pushstring( L, "Materials" );
    lua_newtable( L );
    for ( int i = 0; i < pHdr->numtextures; i++ ) {
      lua_pushstring( L, pHdr->pTexture( i )->pszName() );
      lua_rawseti( L, -2, i + 1 );
    }
    lua_rawset( L, -3 );
  }
  return 1;
}

/*
** HL2SB GMod compat: util.Effect( name, effectData [, allowOverride [, filter]] ).
**
** GMod's util.Effect is the script-facing way to run an effect by name:
**
**   * on the CLIENT it dispatches directly to Lua or native effects without
**     entering the predicted temporary-entity path.
**   * on the SERVER it dispatches the effect as a temp entity, which is how a
**     non-predicted shooter (an NPC, a scripted entity) gets the effect onto
**     every client's screen.
**
** The client applies allowOverride locally. The existing server temp entity
** carries no override flag, but supports the optional prediction or recipient
** filter argument.
*/
#ifdef CLIENT_DLL
static const char s_OPGMPixelVisType[] = "pixelvis_handle_t";
static const int s_OPGMPixelVisTypeID = 31;

static void OPGM_RegisterPixelVis( lua_State *L )
{
  if ( luaL_newmetatable( L, s_OPGMPixelVisType ) )
  {
    lua_pushstring( L, s_OPGMPixelVisType );
    lua_setfield( L, -2, "__type" );
    lua_pushstring( L, s_OPGMPixelVisType );
    lua_setfield( L, -2, "MetaName" );
    lua_pushinteger( L, s_OPGMPixelVisTypeID );
    lua_setfield( L, -2, "MetaID" );
  }
  lua_pop( L, 1 );
  lua_pushinteger( L, s_OPGMPixelVisTypeID );
  lua_setglobal( L, "TYPE_PIXELVISHANDLE" );
}

static int luasrc_UTIL_GetPixelVisibleHandle(lua_State *L) {
  pixelvis_handle_t *handle = (pixelvis_handle_t *)lua_newuserdata(L, sizeof(pixelvis_handle_t));
  *handle = 0;
  luaL_getmetatable( L, s_OPGMPixelVisType );
  lua_setmetatable( L, -2 );
  return 1;
}

static int luasrc_UTIL_PixelVisible(lua_State *L) {
  pixelvis_handle_t *handle = (pixelvis_handle_t *)luaL_testudata( L, 3, s_OPGMPixelVisType );
  if ( !handle )
    return luaL_error( L, "Tried to use a NULL pixelvis_handle_t!" );

  const Vector position = luaL_checkvector( L, 1 );
  const float radius = (float)luaL_checknumber( L, 2 );
  if ( !position.IsValid() || !IsFinite( radius ) )
    return 0;

  pixelvis_queryparams_t params;
  params.Init( position, radius );
  lua_pushnumber( L, PixelVisibility_FractionVisible( params, handle ) );
  return 1;
}
#endif

#ifdef CLIENT_DLL
void HL2SB_DispatchLocalEffect( const char *name, const CEffectData &data, bool allowOverride );
#endif

static int luasrc_UTIL_Effect (lua_State *L) {
  const char *pszName = luaL_checkstring(L, 1);
  CEffectData data = luaL_checkeffect(L, 2);
#ifdef CLIENT_DLL
  const bool bAllowOverride = lua_type( L, 3 ) != LUA_TBOOLEAN || lua_toboolean( L, 3 ) != 0;
  HL2SB_DispatchLocalEffect( pszName, data, bAllowOverride );
#else
  if ( lua_type( L, 4 ) == LUA_TBOOLEAN && lua_toboolean( L, 4 ) ) {
    CPASFilter filter( data.m_vOrigin );
    filter.SetIgnorePredictionCull( true );
    DispatchEffect( pszName, data, filter );
    return 0;
  }

  if ( lua_type( L, 4 ) == LUA_TUSERDATA &&
       ( luaL_testudata( L, 4, "CRecipientFilter" ) || luaL_testudata( L, 4, "CPASFilter" ) ) ) {
    // Temp entities ride snapshots, so reliable and sign-on flags cannot be
    // sent. Copy the recipients and prediction settings before dispatch culls
    // the prediction host, leaving the Lua filter unchanged.
    class EffectSnapshotFilter : public CRecipientFilter {
      bool IsReliable() const override { return false; }
      bool IsInitMessage() const override { return false; }
    };
    EffectSnapshotFilter filter;
    filter.CopyFrom( luaL_checkrecipientfilter( L, 4 ) );
    DispatchEffect( pszName, data, filter );
    return 0;
  }

  DispatchEffect( pszName, data );
#endif
  return 0;
}

/*
** HL2SB GMod compat: util.SpriteTrail( entity, attachment, color, additive,
**                                     startWidth, endWidth, lifetime,
**                                     textureResolution, texture ).
**
** GMod returns the env_spritetrail entity it attaches to `entity`.  The engine
** side of that entity (CSpriteTrail, game/shared/SpriteTrail.cpp) is a real
** networked entity on both realms, but only the server can create one, so this
** is the server implementation; the client returns nil exactly like it would
** for an entity the server owns (the client's copy arrives over the network).
**
** Anchoring: the first cut used CBaseEntity::SetParent() alone.  That only sets
** the *move parent*; CSpriteTrail's client-side GetRenderOrigin() -- which is
** what actually samples every trail point -- reads CSprite::m_hAttachedToEntity
** / m_nAttachment, which only CSprite::SetAttachment() sets.  Every trail the
** engine itself creates is anchored with SetAttachment (env_effectsscript.cpp
** :261, prop_combine_ball.cpp:402, grenade_frag.cpp:178-179,
** env_headcrabcanister.cpp:494), so do the same: the ribbon then follows the
** model's attachment point instead of the entity's bare origin, and it is
** sampled from the same place on both realms.
*/
static int luasrc_UTIL_SpriteTrail (lua_State *L) {
#ifndef CLIENT_DLL
  CBaseEntity *pEntity = lua_toentity( L, 1 );
  int iAttachment = luaL_checkint( L, 2 );
  lua_Color clr = luaL_checkcolor( L, 3 );
  bool bAdditive = luaL_checkboolean( L, 4 );
  float flStartWidth = (float)luaL_checknumber( L, 5 );
  float flEndWidth = (float)luaL_checknumber( L, 6 );
  float flLifetime = (float)luaL_optnumber( L, 7, 1.0f );
  float flTextureResolution = (float)luaL_optnumber( L, 8, 0.0f );
  const char *pszTexture = luaL_checkstring( L, 9 );

  // Scripts hand over 0 / -1 / NaN freely (GMod's own effects do); a zero or
  // negative lifetime would make every point expire on the frame it is recorded
  // (nothing renders, and UpdateTrail() then re-adds a point every frame), and a
  // zero texture resolution would stretch the texture over the whole ribbon.
  if ( !IsFinite( flStartWidth ) || flStartWidth < 0.0f )
    flStartWidth = 0.0f;
  if ( !IsFinite( flEndWidth ) )
    flEndWidth = 0.0f;
  if ( !IsFinite( flLifetime ) || flLifetime <= 0.0f )
    flLifetime = 1.0f;
  if ( !IsFinite( flTextureResolution ) || flTextureResolution <= 0.0f )
    flTextureResolution = ( flStartWidth + flEndWidth ) > 0.0f
                          ? ( 1.0f / ( flStartWidth + flEndWidth ) * 0.5f )
                          : 0.03125f;
  if ( iAttachment < 0 )
    iAttachment = 0;

  Vector vecOrigin = vec3_origin;
  if ( pEntity != NULL ) {
    vecOrigin = pEntity->GetAbsOrigin();
  }

  // HL2SB: precache the trail texture once per session, before the entity is
  // created, so a weapon that is re-created (every pickup / every map reload)
  // does not re-run CSpriteTrail::Precache()'s "Late precache of <vmt>" and its
  // synchronous material + texture load on a live throw.
  if ( HL2SB_PrecacheOnce( pszTexture ) ) {
    CBaseEntity::PrecacheModel( pszTexture );
  }

  CSpriteTrail *pTrail = CSpriteTrail::SpriteTrailCreate( pszTexture, vecOrigin, true );
  if ( pTrail == NULL ) {
    lua_pushnil( L );
    return 1;
  }

  pTrail->SetStartWidth( flStartWidth );
  pTrail->SetEndWidth( flEndWidth );
  pTrail->SetLifeTime( flLifetime );
  pTrail->SetTextureResolution( flTextureResolution );
  pTrail->SetRenderColor( clr.r(), clr.g(), clr.b() );
  pTrail->SetBrightness( clr.a() );
  pTrail->SetRenderMode( bAdditive ? kRenderGlow : kRenderTransAlpha );

  if ( pEntity != NULL ) {
    pTrail->SetParent( pEntity, iAttachment );
    pTrail->SetLocalOrigin( vec3_origin );
    // ... and the attachment, the way the engine's own trails do it.  If the
    // model has no such attachment, CSpriteTrail::GetRenderOrigin() falls back
    // to the entity's origin on its own (SpriteTrail.cpp:537-553), so a bad
    // index degrades to the old behaviour instead of moving the ribbon.
    pTrail->SetAttachment( pEntity, iAttachment );
  }

  lua_pushentity( L, pTrail );
  return 1;
#else
  lua_pushnil( L );
  return 1;
#endif
}

/*
** HL2SB GMod compat: util.BlastDamage( inflictor, attacker, origin, radius, damage ).
** Server-side in GMod too (the client has no authoritative damage model).
**
** The Nyan bomb calls this from ENT:PhysicsCollide with self:GetOwner() as the
** attacker, and the owner is already gone whenever the bomb outlives its owner
** (dropped, disconnected, or the weapon was removed) -- so a NULL attacker and a
** NULL inflictor are both reachable here, as are zero/negative/absurd radii from
** a script.  g_pGameRules itself is NULL outside a live server (level shutdown,
** a menu-state Lua call), and dereferencing it is an outright null-pointer
** crash, so guard before dispatching.
*/
static int luasrc_UTIL_BlastDamage (lua_State *L) {
#ifndef CLIENT_DLL
  CBaseEntity *pInflictor = lua_toentity( L, 1 );
  CBaseEntity *pAttacker = lua_toentity( L, 2 );
  Vector vecOrigin = luaL_checkvector( L, 3 );
  float flRadius = (float)luaL_checknumber( L, 4 );
  float flDamage = (float)luaL_checknumber( L, 5 );

  if ( g_pGameRules == NULL ) {
    HL2SB_WarnOnce( "blastdamage-norules",
      "util.BlastDamage called with g_pGameRules == NULL (level shutting down?); ignored" );
    return 0;
  }

  if ( !IsFinite( flRadius ) || flRadius < 0.0f || !vecOrigin.IsValid() )
    return 0;
  if ( !IsFinite( flDamage ) )
    flDamage = 0.0f;

  if ( pInflictor == NULL ) {
    pInflictor = pAttacker;
  }

  // A blast with no inflictor AND no attacker is legitimate (a map object
  // exploding), but it is also what an addon ends up with when its owner entity
  // died first -- which is worth one line in the log, because RadiusDamage()
  // attributes the damage to the world and nothing else records it.
  if ( pAttacker == NULL ) {
    HL2SB_WarnOnce( "blastdamage-noattacker",
      "util.BlastDamage with a NULL attacker (owner entity already gone); damage is attributed to the world" );
  }

  CTakeDamageInfo info( pInflictor, pAttacker, vec3_origin, vecOrigin, flDamage, DMG_BLAST, 0, &vecOrigin );
  RadiusDamage( info, vecOrigin, flRadius, CLASS_NONE, NULL );
#endif
  return 0;
}

#ifndef CLIENT_DLL
void OPGM_ScreenShakeFiltered( const Vector &center, float amplitude, float frequency, float duration,
                              float radius, ShakeCommand_t command, bool airShake, const IRecipientFilter *pRecipients );
#endif

static int luasrc_UTIL_ScreenShake (lua_State *L) {
  const Vector center = luaL_checkvector( L, 1 );
  const float amplitude = (float)luaL_checknumber( L, 2 );
  const float frequency = (float)luaL_checknumber( L, 3 );
  const float duration = (float)luaL_checknumber( L, 4 );
  const float radius = (float)luaL_checknumber( L, 5 );
  if ( !IsFinite( amplitude ) || !IsFinite( frequency ) || !IsFinite( duration ) || !IsFinite( radius ) )
    return 0;

#ifdef CLIENT_DLL
  // Local shakes apply directly to the view without radius or ground checks.
  ScreenShake_t shake = { SHAKE_START, amplitude, frequency, duration };
  vieweffects->Shake( shake );
#else
  const IRecipientFilter *pRecipients = NULL;
  if ( luaL_testudata( L, 7, "CRecipientFilter" ) || luaL_testudata( L, 7, "CPASFilter" ) )
    pRecipients = &luaL_checkrecipientfilter( L, 7 );
  OPGM_ScreenShakeFiltered( center, amplitude, frequency, duration, radius, SHAKE_START,
                           lua_toboolean( L, 6 ) != 0, pRecipients );
#endif
  return 0;
}

#ifndef CLIENT_DLL
// The world BSP marks points outside its playable space with cluster -1.
static int luasrc_UTIL_IsInWorld (lua_State *L) {
  const bool bVector = luaL_testudata( L, 1, LUA_VECTORLIBNAME ) != NULL;
  lua_pushboolean( L, bVector && engine->GetClusterForOrigin( lua_tovector( L, 1 ) ) != -1 );
  return 1;
}
#endif

// -----------------------------------------------------------------------------
// Serialization for util.TableToJSON and util.JSONToTable.
//
// The decoder walks the validated KeyValues tree alongside the original JSON
// tokens to retain booleans, numeric values, and the object/array distinction.
// The encoder emits JSON directly from the Lua table.
// -----------------------------------------------------------------------------

static void JSON_EmitEscaped( CUtlString &out, const char *psz )
{
	for ( const char *p = psz; *p != '\0'; ++p )
	{
		unsigned char c = (unsigned char)*p;
		switch ( c )
		{
			case '"':  out += "\\\""; break;
			case '\\': out += "\\\\"; break;
			case '\b': out += "\\b";  break;
			case '\f': out += "\\f";  break;
			case '\n': out += "\\n";  break;
			case '\r': out += "\\r";  break;
			case '\t': out += "\\t";  break;
			default:
				if ( c < 0x20 )
				{
					char szTmp[ 8 ];
					V_sprintf_safe( szTmp, "\\u%04x", c );
					out += szTmp;
				}
				else
				{
					char szCh[ 2 ] = { (char)c, '\0' };
					out += szCh;
				}
		}
	}
}

static void JSON_EmitNumber( CUtlString &out, lua_Number num )
{
	char szNum[ 40 ];
	if ( num > -9.0e15 && num < 9.0e15 && num == (double)(long long)num )
		V_sprintf_safe( szNum, "%lld", (long long)num );
	else
		V_sprintf_safe( szNum, "%.17g", num );
	out += szNum;
}

static void JSON_EmitValue( lua_State *L, int idx, CUtlString &out, bool pretty, int depth, int indent );

static bool JSON_IsArray( lua_State *L, int idx, lua_Integer *pnOut )
{
	if ( !lua_checkstack( L, 8 ) ) luaL_error( L, "JSON stack overflow" );
	lua_Integer n = luaL_len( L, idx );
	// GMod serializes an empty table as an empty JSON array.  Still inspect
	// all keys below: a table with only string keys is an object even when
	// its Lua length is zero.

	// keys 1..n must all be present...
	for ( lua_Integer k = 1; k <= n; k++ )
	{
		lua_rawgeti( L, idx, k );
		bool bNil = lua_isnil( L, -1 );
		lua_pop( L, 1 );
		if ( bNil )
			return false;
	}

	// ...and there must be no other keys at all
	lua_Integer count = 0;
	lua_pushnil( L );
	while ( lua_next( L, idx ) != 0 )
	{
		count++;
		lua_pop( L, 1 );
	}
	if ( count != n )
		return false;

	*pnOut = n;
	return true;
}

static void JSON_EmitTable( lua_State *L, int idx, CUtlString &out, bool pretty, int depth, int indent )
{
	if ( !lua_checkstack( L, 8 ) ) luaL_error( L, "JSON stack overflow" );
	if ( depth > 128 )
	{
		// cycle / pathological nesting - drop the value rather than overflowing
		out += "null";
		return;
	}

	// work on an absolute stack index: everything below pushes/pops around it
	lua_pushvalue( L, idx );
	int i = lua_gettop( L );

	lua_Integer n = 0;
	bool isArray = JSON_IsArray( L, i, &n );

	if ( isArray )
	{
		out += "[";
		for ( lua_Integer k = 1; k <= n; k++ )
		{
			if ( pretty ) { out += "\n"; for ( int s = 0; s <= indent; s++ ) out += "    "; }
			lua_rawgeti( L, i, k );
			JSON_EmitValue( L, -1, out, pretty, depth + 1, indent + 1 );
			lua_pop( L, 1 );
			if ( k < n ) out += ",";
		}
		if ( pretty && n > 0 ) { out += "\n"; for ( int s = 0; s < indent; s++ ) out += "    "; }
		out += "]";
		lua_pop( L, 1 );
		return;
	}

	out += "{";
	bool bFirst = true;
	lua_pushnil( L );
	while ( lua_next( L, i ) != 0 )
	{
		// value at -1, key at -2.  GMod: non-serializable values are dropped
		// "as if it wasn't in the table"; all keys become strings.
		int keyType = lua_type( L, -2 );
		int valueType = lua_type( L, -1 );

		bool bSkip = ( valueType == LUA_TNIL || valueType == LUA_TFUNCTION ||
					   ( valueType == LUA_TUSERDATA && !luaL_testudata( L, -1, LUA_VECTORLIBNAME ) &&
					     !luaL_testudata( L, -1, LUA_QANGLELIBNAME ) ) ||
					   ( keyType != LUA_TSTRING && keyType != LUA_TNUMBER ) );
		if ( bSkip )
		{
			lua_pop( L, 1 );
			continue;
		}

		if ( !bFirst ) out += ",";
		bFirst = false;
		if ( pretty ) { out += "\n"; for ( int s = 0; s <= indent; s++ ) out += "    "; }

		out += "\"";
		if ( keyType == LUA_TNUMBER )
			JSON_EmitNumber( out, lua_tonumber( L, -2 ) );	// number keys stringify
		else
			JSON_EmitEscaped( out, lua_tostring( L, -2 ) );
		out += "\": ";

		JSON_EmitValue( L, -1, out, pretty, depth + 1, indent + 1 );
		lua_pop( L, 1 );
	}
	if ( pretty && !bFirst ) { out += "\n"; for ( int s = 0; s < indent; s++ ) out += "    "; }
	out += "}";
	lua_pop( L, 1 );
}

static void JSON_EmitValue( lua_State *L, int idx, CUtlString &out, bool pretty, int depth, int indent )
{
	if ( !lua_checkstack( L, 8 ) ) luaL_error( L, "JSON stack overflow" );
	// copy to an absolute index - idx may be relative (lua_rawgeti results etc.)
	lua_pushvalue( L, idx );
	int i = lua_gettop( L );

	switch ( lua_type( L, i ) )
	{
		case LUA_TNIL:		out += "null"; break;
		case LUA_TBOOLEAN:	out += lua_toboolean( L, i ) ? "true" : "false"; break;
		case LUA_TNUMBER:	JSON_EmitNumber( out, lua_tonumber( L, i ) ); break;
		case LUA_TSTRING:
			out += "\"";
			JSON_EmitEscaped( out, lua_tostring( L, i ) );
			out += "\"";
			break;
		case LUA_TTABLE:	JSON_EmitTable( L, i, out, pretty, depth, indent ); break;
		case LUA_TUSERDATA:
		{
			// Vectors and angles use the same string representation as saves.
			const bool bIsVector = luaL_testudata( L, i, LUA_VECTORLIBNAME ) != NULL;
			const bool bIsAngle = luaL_testudata( L, i, LUA_QANGLELIBNAME ) != NULL;

			if ( bIsVector )
			{
				const Vector &v = luaL_checkvector( L, i );
				out += "\"[";
				JSON_EmitNumber( out, v.x );
				out += " ";
				JSON_EmitNumber( out, v.y );
				out += " ";
				JSON_EmitNumber( out, v.z );
				out += "]\"";
			}
			else if ( bIsAngle )
			{
				const QAngle &a = luaL_checkangle( L, i );
				out += "\"{";
				JSON_EmitNumber( out, a.x );
				out += " ";
				JSON_EmitNumber( out, a.y );
				out += " ";
				JSON_EmitNumber( out, a.z );
				out += "}\"";
			}
			else
			{
				out += "null";
			}
			break;
		}
		default:			out += "null"; break;
	}

	lua_pop( L, 1 );
}

// util.TableToJSON( table, prettyPrint=false )
LUA_API int luasrc_UTIL_TableToJSON( lua_State *L )
{
	luaL_checktype( L, 1, LUA_TTABLE );

	bool pretty = ( lua_toboolean( L, 2 ) != 0 );

	CUtlString out;
	JSON_EmitTable( L, 1, out, pretty, 0, 0 );

	lua_pushstring( L, out.Get() );
	return 1;
}

// walk a KeyValues tree (from the JSON parser) back into a Lua value/table
static void JSON_SkipWhitespace( const char *&p )
{
	for ( ;; )
	{
		while ( *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' ) ++p;
		if ( p[0] != '/' )
			return;
		if ( p[1] == '/' )
		{
			p += 2;
			while ( *p && *p != '\r' && *p != '\n' ) ++p;
		}
		else if ( p[1] == '*' )
		{
			p += 2;
			while ( *p && !( p[0] == '*' && p[1] == '/' ) ) ++p;
			if ( *p ) p += 2;
		}
		else
			return;
	}
}

static void JSON_SkipString( const char *&p )
{
	const char quote = *p;
	if ( quote != '"' && quote != '\'' ) return;
	++p;
	while ( *p && *p != quote )
	{
		if ( *p == '\\' && p[1] ) ++p;
		++p;
	}
	if ( *p ) ++p;
}

static void OPGM_JSONSkipRemainingChildren( const char *&p )
{
	int depth = 0;
	while ( *p )
	{
		JSON_SkipWhitespace( p );
		if ( *p == '"' || *p == '\'' )
		{
			JSON_SkipString( p );
			continue;
		}
		if ( *p == '{' || *p == '[' )
			++depth;
		else if ( *p == '}' || *p == ']' )
		{
			if ( depth == 0 )
				return;
			--depth;
		}
		if ( *p )
			++p;
	}
}

static void JSON_KVToLua( lua_State *L, KeyValues *pNode, const char *&pJson, bool ignoreLimits, bool ignoreConversions )
{
	if ( !lua_checkstack( L, 8 ) ) luaL_error( L, "JSON stack overflow" );
	JSON_SkipWhitespace( pJson );
	const char token = *pJson;
	if ( token == 't' || token == 'f' )
	{
		lua_pushboolean( L, token == 't' );
		pJson += token == 't' ? 4 : 5;
		return;
	}
	if ( token == 'n' )
	{
		lua_pushnil( L );
		pJson += 4;
		return;
	}
	if ( token == '"' || token == '\'' )
	{
		const char *value = pNode->GetString();
		float x, y, z;
		int end = 0;
		if ( !ignoreConversions && value[0] == '[' &&
		     sscanf( value, "[ %f %f %f ]%n", &x, &y, &z, &end ) == 3 && end > 0 && value[end] == '\0' )
			lua_pushvector( L, Vector( x, y, z ) );
		else if ( !ignoreConversions && value[0] == '{' &&
		          sscanf( value, "{ %f %f %f }%n", &x, &y, &z, &end ) == 3 && end > 0 && value[end] == '\0' )
			lua_pushangle( L, QAngle( x, y, z ) );
		else
			lua_pushstring( L, value );
		JSON_SkipString( pJson );
		return;
	}
	if ( token != '{' && token != '[' )
	{
		char *pEnd = NULL;
		const double number = strtod( pJson, &pEnd );
		lua_pushnumber( L, number );
		pJson = pEnd;
		return;
	}
	const bool isArray = token == '[';
	++pJson;
	KeyValues *pChild = pNode->GetFirstSubKey();

	if ( pChild == NULL )
	{
		JSON_SkipWhitespace( pJson );
		++pJson;
		lua_newtable( L );
		return;
	}

	lua_newtable( L );

	int arrayIdx = 0;
	int nEntries = 0;
	for ( KeyValues *p = pChild; p != NULL; p = p->GetNextKey() )
	{
		if ( !ignoreLimits && nEntries++ >= 15000 )
		{
			OPGM_JSONSkipRemainingChildren( pJson );
			break;
		}
		JSON_SkipWhitespace( pJson );
		const char *pKeyStart = NULL;
		const char *pKeyEnd = NULL;
		if ( !isArray )
		{
			pKeyStart = pJson;
			JSON_SkipString( pJson );
			pKeyEnd = pJson;
			JSON_SkipWhitespace( pJson );
			++pJson; // colon
		}
		if ( isArray )
		{
			JSON_KVToLua( L, p, pJson, ignoreLimits, ignoreConversions );
			lua_rawseti( L, -2, ++arrayIdx );
		}
		else
		{
			bool bEscaped = false;
			for ( const char *pKey = pKeyStart + 1; pKey < pKeyEnd - 1; ++pKey )
				if ( *pKey == '\\' ) { bEscaped = true; break; }
			if ( bEscaped )
			{
				CUtlString keyJson( "{\"value\":" );
				keyJson.Append( pKeyStart, (int)( pKeyEnd - pKeyStart ) );
				keyJson += "}";
				KeyValuesJSONParser keyParser( keyJson.Get() );
				KeyValues *pKeyRoot = keyParser.ParseFile();
				KeyValues *pKeyValue = pKeyRoot ? pKeyRoot->GetFirstSubKey() : NULL;
				lua_pushstring( L, pKeyValue ? pKeyValue->GetString() : "" );
				if ( pKeyRoot ) pKeyRoot->deleteThis();
			}
			else
				lua_pushlstring( L, pKeyStart + 1, pKeyEnd - pKeyStart - 2 );
			// Use Lua's numeric conversion so Workshop IDs survive on platforms
			// where long is 32-bit. The opt-out keeps object keys as strings.
			if ( !ignoreConversions )
			{
				int isNumber = 0;
				const lua_Number numericKey = lua_tonumberx( L, -1, &isNumber );
				if ( isNumber )
				{
					lua_pop( L, 1 );
					lua_pushnumber( L, numericKey );
				}
			}
			JSON_KVToLua( L, p, pJson, ignoreLimits, ignoreConversions );
			lua_settable( L, -3 );
		}
		JSON_SkipWhitespace( pJson );
		if ( *pJson == ',' ) ++pJson;
	}
	JSON_SkipWhitespace( pJson );
	++pJson; // closing bracket or brace

}

// util.JSONToTable( json )
LUA_API int luasrc_UTIL_JSONToTable( lua_State *L )
{
	const char *pszJson = luaL_checkstring( L, 1 );

	KeyValuesJSONParser parser( pszJson );
	KeyValues *pRoot = parser.ParseFile();
	if ( pRoot == NULL )
	{
		lua_pushnil( L );
		return 1;
	}

	JSON_KVToLua( L, pRoot, pszJson,
		lua_type( L, 2 ) == LUA_TBOOLEAN && lua_toboolean( L, 2 ),
		lua_type( L, 3 ) == LUA_TBOOLEAN && lua_toboolean( L, 3 ) );
	pRoot->deleteThis();
	return 1;
}

// The shared physprops global (game/shared/physics_shared.h:29 in the game
// trees); declared here so the surface-property bindings do not need to drag
// all of physics_shared.h into this file.
extern IPhysicsSurfaceProps *physprops;

// The shared block's filesystem handle (lfilesystem.cpp has its own copy).
static IFileSystem *HL2SB_UtilFS( void )
{
	return filesystem;
}

// util.IsValidModel's "model file doesn't exist on disk" test.
static bool HL2SB_UtilModelExistsOnDisk( const char *pName )
{
	return HL2SB_UtilFS()->FileExists( pName, "GAME" ) ||
	       HL2SB_UtilFS()->FileExists( pName, "MOD" );
}

//=============================================================================
// Shared utility bindings.
//
// Covers the members addons reach for that the Source-era UTIL_* bindings
// above did not: codecs (Base64/CRC/MD5/SHA1/SHA256/Compress/Decompress),
// SteamID conversion, the geometry/intersection family, surface property
// data, model validity, activity/anim-event name lookups, BlastDamageInfo,
// GMod-shape TraceEntityHull, FilterText and the menu path helpers.  The wiki
// page text backing each contract is in D:\project\wiki\UTIL_*.txt.
//=============================================================================

//-----------------------------------------------------------------------------
// Wrapped Base64 uses 54-byte groups (72 encoded characters).
//-----------------------------------------------------------------------------
static const char s_szBase64Alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static int luasrc_util_Base64Encode (lua_State *L) {
  size_t nLen = 0;
  const unsigned char *pIn = (const unsigned char *)luaL_checklstring( L, 1, &nLen );
  bool bInline = ( lua_toboolean( L, 2 ) != 0 );

  if ( nLen == 0 ) {
    lua_pushstring( L, "" );
    return 1;
  }

  size_t nB64 = ( ( nLen + 2 ) / 3 ) * 4;
  const size_t nWrapColumns = 72;
  size_t nBreaks = bInline ? 0 : ( nB64 / nWrapColumns ) + 1;
  char *pOut = (char *)malloc( nB64 + nBreaks + 1 );
  if ( !pOut ) {
    lua_pushnil( L );
    return 1;
  }

  size_t nOut = 0;
  size_t nLine = 0;
  size_t i = 0;
  while ( i < nLen ) {
    size_t nRemain = ( nLen - i >= 3 ) ? 3 : ( nLen - i );
    unsigned int nBits = (unsigned int)pIn[ i ] << 16;
    if ( nRemain > 1 ) nBits |= (unsigned int)pIn[ i + 1 ] << 8;
    if ( nRemain > 2 ) nBits |= (unsigned int)pIn[ i + 2 ];
    i += nRemain;

    pOut[ nOut++ ] = s_szBase64Alphabet[ ( nBits >> 18 ) & 0x3F ];
    pOut[ nOut++ ] = s_szBase64Alphabet[ ( nBits >> 12 ) & 0x3F ];
    pOut[ nOut++ ] = ( nRemain >= 2 ) ? s_szBase64Alphabet[ ( nBits >> 6 ) & 0x3F ] : '=';
    pOut[ nOut++ ] = ( nRemain >= 3 ) ? s_szBase64Alphabet[ nBits & 0x3F ] : '=';

    if ( !bInline ) {
      nLine += 4;
      if ( nLine >= nWrapColumns && i < nLen ) {
        pOut[ nOut++ ] = '\n';
        nLine = 0;
      }
    }
  }

  lua_pushlstring( L, pOut, nOut );
  free( pOut );
  return 1;
}

static int luasrc_util_Base64Decode (lua_State *L) {
  size_t nLen = 0;
  const char *pIn = luaL_checklstring( L, 1, &nLen );

  if ( nLen == 0 ) {
    lua_pushstring( L, "" );
    return 1;
  }

  char *pOut = (char *)malloc( nLen + 3 );
  if ( !pOut ) {
    lua_pushnil( L );
    return 1;
  }

  static signed char s_Reverse[ 256 ];
  static bool s_bReverseInit = false;
  if ( !s_bReverseInit ) {
    memset( s_Reverse, -1, sizeof( s_Reverse ) );
    for ( int i = 0; i < 64; i++ )
      s_Reverse[ (unsigned char)s_szBase64Alphabet[ i ] ] = (signed char)i;
    s_Reverse[ (unsigned char)'-' ] = 62;	// URL-safe tolerance
    s_Reverse[ (unsigned char)'_' ] = 63;
    s_bReverseInit = true;
  }

  unsigned int nBits = 0;
  int nBitsCollected = 0;
  size_t nOut = 0;
  for ( size_t i = 0; i < nLen; i++ ) {
    unsigned char c = (unsigned char)pIn[ i ];
    if ( c == '\n' || c == '\r' || c == ' ' || c == '\t' || c == '\v' || c == '\f' || c == '=' )
      continue;

    int nValue = s_Reverse[ c ];
    if ( nValue < 0 ) {
      free( pOut );
      lua_pushnil( L );
      return 1;
    }

    nBits = ( nBits << 6 ) | (unsigned int)nValue;
    nBitsCollected += 6;

    if ( nBitsCollected >= 8 ) {
      nBitsCollected -= 8;
      pOut[ nOut++ ] = (char)( ( nBits >> nBitsCollected ) & 0xFF );
    }
  }

  lua_pushlstring( L, pOut, nOut );
  free( pOut );
  return 1;
}

//-----------------------------------------------------------------------------
// Checksums: CRC32, MD5, SHA1, SHA256.  CRC returns the unsigned decimal
// spelling (its wiki example prints "3904355907"); the hashes are lower-case
// hex.
//-----------------------------------------------------------------------------
static int luasrc_util_CRC (lua_State *L) {
  size_t nLen = 0;
  const char *pIn = luaL_checklstring( L, 1, &nLen );
  CRC32_t nCrc = CRC32_ProcessSingleBuffer( pIn, (int)nLen );
  char szBuf[ 16 ];
  Q_snprintf( szBuf, sizeof( szBuf ), "%u", (unsigned int)nCrc );
  lua_pushstring( L, szBuf );
  return 1;
}

static int luasrc_util_MD5 (lua_State *L) {
  size_t nLen = 0;
  const char *pIn = luaL_checklstring( L, 1, &nLen );
  MD5Context_t ctx;
  MD5Init( &ctx );
  MD5Update( &ctx, (unsigned char const *)pIn, (unsigned int)nLen );
  unsigned char digest[ MD5_DIGEST_LENGTH ];
  MD5Final( digest, &ctx );

  char szBuf[ MD5_DIGEST_LENGTH * 2 + 1 ];
  for ( int i = 0; i < MD5_DIGEST_LENGTH; i++ )
    Q_snprintf( szBuf + i * 2, 3, "%02x", digest[ i ] );
  lua_pushstring( L, szBuf );
  return 1;
}

static int luasrc_util_SHA1 (lua_State *L) {
  size_t nLen = 0;
  const char *pIn = luaL_checklstring( L, 1, &nLen );
  CSHA1 sha1;
  sha1.Update( (unsigned char *)pIn, (unsigned int)nLen );
  sha1.Final();
  unsigned char digest[ 20 ];
  sha1.GetHash( digest );

  char szBuf[ 41 ];
  for ( int i = 0; i < 20; i++ )
    Q_snprintf( szBuf + i * 2, 3, "%02x", digest[ i ] );
  lua_pushstring( L, szBuf );
  return 1;
}

// util.SHA256.  The fork's crypto set stops at SHA1, so the FIPS 180-4
// compression function is inlined here.
static const unsigned int s_Sh256K[ 64 ] = {
	0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
	0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
	0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
	0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
	0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
	0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
	0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
	0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

#define SH256_ROTR( x, n ) ( ( ( x ) >> ( n ) ) | ( ( x ) << ( 32 - ( n ) ) ) )
#define SH256_CH( x, y, z ) ( ( ( x ) & ( y ) ) ^ ( ~( x ) & ( z ) ) )
#define SH256_MAJ( x, y, z ) ( ( ( x ) & ( y ) ) ^ ( ( x ) & ( z ) ) ^ ( ( y ) & ( z ) ) )
#define SH256_EP0( x ) ( SH256_ROTR( x, 2 ) ^ SH256_ROTR( x, 13 ) ^ SH256_ROTR( x, 22 ) )
#define SH256_EP1( x ) ( SH256_ROTR( x, 6 ) ^ SH256_ROTR( x, 11 ) ^ SH256_ROTR( x, 25 ) )
#define SH256_SIG0( x ) ( SH256_ROTR( x, 7 ) ^ SH256_ROTR( x, 18 ) ^ ( ( x ) >> 3 ) )
#define SH256_SIG1( x ) ( SH256_ROTR( x, 17 ) ^ SH256_ROTR( x, 19 ) ^ ( ( x ) >> 10 ) )

int HL2SB_LuaSHA256 (lua_State *L) {
  size_t nLen = 0;
  const char *pIn = luaL_checklstring( L, 1, &nLen );

  unsigned int h[ 8 ] = {
    0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
  };

  size_t nBlocks = ( nLen + 1 + 8 + 63 ) / 64;
  unsigned char *pMsg = (unsigned char *)malloc( nBlocks * 64 );
  if ( !pMsg ) {
    lua_pushnil( L );
    return 1;
  }
  memset( pMsg, 0, nBlocks * 64 );
  memcpy( pMsg, pIn, nLen );
  pMsg[ nLen ] = 0x80;
  unsigned long long nBits = (unsigned long long)nLen * 8;
  for ( int i = 0; i < 8; i++ )
    pMsg[ nBlocks * 64 - 1 - i ] = (unsigned char)( ( nBits >> ( 8 * i ) ) & 0xFF );

  for ( size_t nBlock = 0; nBlock < nBlocks; nBlock++ ) {
    unsigned int w[ 64 ];
    for ( int i = 0; i < 16; i++ ) {
      const unsigned char *p = pMsg + nBlock * 64 + i * 4;
      w[ i ] = ( (unsigned int)p[ 0 ] << 24 ) | ( (unsigned int)p[ 1 ] << 16 ) |
               ( (unsigned int)p[ 2 ] << 8 ) | (unsigned int)p[ 3 ];
    }
    for ( int i = 16; i < 64; i++ )
      w[ i ] = SH256_SIG1( w[ i - 2 ] ) + w[ i - 7 ] + SH256_SIG0( w[ i - 15 ] ) + w[ i - 16 ];

    unsigned int a = h[ 0 ], b = h[ 1 ], c = h[ 2 ], d = h[ 3 ];
    unsigned int e = h[ 4 ], f = h[ 5 ], g = h[ 6 ], hh = h[ 7 ];
    for ( int i = 0; i < 64; i++ ) {
      unsigned int t1 = hh + SH256_EP1( e ) + SH256_CH( e, f, g ) + s_Sh256K[ i ] + w[ i ];
      unsigned int t2 = SH256_EP0( a ) + SH256_MAJ( a, b, c );
      hh = g; g = f; f = e; e = d + t1;
      d = c; c = b; b = a; a = t1 + t2;
    }
    h[ 0 ] += a; h[ 1 ] += b; h[ 2 ] += c; h[ 3 ] += d;
    h[ 4 ] += e; h[ 5 ] += f; h[ 6 ] += g; h[ 7 ] += hh;
  }
  free( pMsg );

  char szBuf[ 65 ];
  for ( int i = 0; i < 8; i++ )
    Q_snprintf( szBuf + i * 8, 9, "%08x", h[ i ] );
  lua_pushstring( L, szBuf );
  return 1;
}

//-----------------------------------------------------------------------------
// util.Compress emits five LZMA property bytes and an eight-byte little-endian
// uncompressed size, followed by the compressed data. Decompress also accepts
// buffers saved by earlier OpenGMod builds and engine LZMA-wrapped blobs.
//-----------------------------------------------------------------------------
static void *HL2SB_LzmaAlloc( void *p, size_t size ) { (void)p; return malloc( size ); }
static void HL2SB_LzmaFree( void *p, void *address ) { (void)p; free( address ); }

static int luasrc_util_Compress (lua_State *L) {
  size_t nLen = 0;
  const char *pIn = luaL_checklstring( L, 1, &nLen );

  if ( nLen == 0 ) {
    lua_pushstring( L, "" );
    return 1;
  }

  if ( nLen > INT_MAX )
    return 0;
  const size_t nHeaderSize = LZMA_PROPS_SIZE + 8;
  SizeT nDestLen = nLen + nLen / 3 + 128;
  Byte *pDest = static_cast<Byte *>( malloc( nHeaderSize + nDestLen ) );
  if ( !pDest )
    return 0;

  CLzmaEncProps props;
  LzmaEncProps_Init( &props );
  props.level = 5;
  props.dictSize = 1 << 16;
  props.lc = 3;
  props.lp = 0;
  props.pb = 2;
  props.fb = 32;
  props.numThreads = 2;

  SizeT nPropsSize = LZMA_PROPS_SIZE;

  ISzAlloc alloc = { HL2SB_LzmaAlloc, HL2SB_LzmaFree };
  const SRes res = LzmaEncode( pDest + nHeaderSize, &nDestLen, reinterpret_cast<const Byte *>( pIn ), nLen,
                              &props, pDest, &nPropsSize, 0, NULL, &alloc, &alloc );
  if ( res != SZ_OK || nPropsSize != LZMA_PROPS_SIZE ) {
    free( pDest );
    return 0;
  }

  for ( int i = 0; i < 8; ++i )
    pDest[ LZMA_PROPS_SIZE + i ] = static_cast<Byte>( static_cast<uint64>( nLen ) >> ( 8 * i ) );

  lua_pushlstring( L, reinterpret_cast<const char *>( pDest ), nHeaderSize + nDestLen );
  free( pDest );
  return 1;
}

static bool OPGM_UtilDecodeLzma( lua_State *L, const char *pInput, size_t nInput,
                                uint64 nSize, size_t nMaxSize )
{
  const size_t nHeaderSize = LZMA_PROPS_SIZE + 8;
  if ( nInput <= nHeaderSize || nSize == 0 || nSize > INT_MAX || ( nMaxSize && nSize > nMaxSize ) )
    return false;

  const Byte *pBytes = reinterpret_cast<const Byte *>( pInput );
  const uint32 nDictionarySize = static_cast<uint32>( pBytes[1] ) |
    ( static_cast<uint32>( pBytes[2] ) << 8 ) |
    ( static_cast<uint32>( pBytes[3] ) << 16 ) |
    ( static_cast<uint32>( pBytes[4] ) << 24 );
  if ( pBytes[0] >= 225 || nDictionarySize < 4096 )
    return false;

  SizeT nOutput = static_cast<SizeT>( nSize );
  Byte *pOut = static_cast<Byte *>( malloc( nOutput ) );
  if ( !pOut )
    return false;

  SizeT nData = nInput - nHeaderSize;
  ELzmaStatus status;
  ISzAlloc alloc = { HL2SB_LzmaAlloc, HL2SB_LzmaFree };
  const SRes result = LzmaDecode( pOut, &nOutput, pBytes + nHeaderSize, &nData,
    pBytes, LZMA_PROPS_SIZE, LZMA_FINISH_ANY, &status, &alloc );
  const bool bSuccess = result == SZ_OK && nOutput == nSize;
  if ( bSuccess )
    lua_pushlstring( L, reinterpret_cast<const char *>( pOut ), nOutput );
  free( pOut );
  return bSuccess;
}

static int luasrc_util_Decompress (lua_State *L) {
  size_t nLen = 0;
  const char *pIn = luaL_checklstring( L, 1, &nLen );
  if ( nLen == 0 ) {
    lua_pushliteral( L, "" );
    return 1;
  }

  size_t nMaxSize = 0;
  if ( lua_type( L, 2 ) == LUA_TNUMBER ) {
    const double limit = lua_tonumber( L, 2 );
    // A supplied number limits the output to at least one byte. Guard the
    // conversion and match the x64 binding's fallback for out-of-range input.
    nMaxSize = limit >= 1.0 && limit < 2147483648.0 ? static_cast<size_t>( limit ) : 1;
  }

  // The engine's own LZMA-wrapped blobs (BSP lumps, older data) go through
  // tier1's CLZMA directly (the utils/lzma glue is not linked into the game).
  if ( nLen >= sizeof( unsigned int ) && CLZMA::IsCompressed( (unsigned char *)pIn ) ) {
    if ( nLen < sizeof( lzma_header_t ) ) {
      lua_pushnil( L );
      return 1;
    }
    lzma_header_t header;
    memcpy( &header, pIn, sizeof( header ) );
    if ( static_cast<size_t>( LittleLong( header.lzmaSize ) ) > nLen - sizeof( header ) ) {
      lua_pushnil( L );
      return 1;
    }
    unsigned int nActual = CLZMA::GetActualSize( (unsigned char *)pIn );
    if ( nActual == 0 || ( nMaxSize > 0 && nActual > nMaxSize ) ) {
      lua_pushnil( L );
      return 1;
    }
    unsigned char *pOut = (unsigned char *)malloc( nActual );
    if ( !pOut ) {
      lua_pushnil( L );
      return 1;
    }
    if ( CLZMA::Uncompress( (unsigned char *)pIn, pOut ) == 0 ) {
      free( pOut );
      lua_pushnil( L );
      return 1;
    }
    lua_pushlstring( L, (const char *)pOut, nActual );
    free( pOut );
    return 1;
  }

  constexpr size_t nSizeBytes = 8;
  constexpr size_t nAloneHeaderSize = LZMA_PROPS_SIZE + nSizeBytes;
  if ( nLen <= nAloneHeaderSize )
    return 0;

  const auto readSize = [nSizeBytes]( const char *pSize ) {
    unsigned long long size = 0;
    for ( size_t i = nSizeBytes; i > 0; --i )
      size = ( size << 8 ) | static_cast<unsigned char>( pSize[i - 1] );
    return size;
  };

  const uint64 nSize = readSize( pIn + LZMA_PROPS_SIZE );
  if ( OPGM_UtilDecodeLzma( L, pIn, nLen, nSize, nMaxSize ) )
    return 1;

  // Earlier OpenGMod versions wrote an extra size before the standard header.
  if ( nLen > nSizeBytes + nAloneHeaderSize ) {
    const uint64 nPrefixedSize = readSize( pIn );
    const uint64 nInnerSize = readSize( pIn + nSizeBytes + LZMA_PROPS_SIZE );
    if ( ( nPrefixedSize == nInnerSize || nInnerSize == ~0ull ) &&
         OPGM_UtilDecodeLzma( L, pIn + nSizeBytes, nLen - nSizeBytes, nPrefixedSize, nMaxSize ) )
      return 1;
  }
  return 0;
}

//-----------------------------------------------------------------------------
// util.SteamIDTo64 / util.SteamIDFrom64.  64-bit arithmetic -- Lua numbers
// lose precision above 2^53, so this is C++ even though the math is simple.
// From64 loses universe/account-type/instance the way GMod's does.
//-----------------------------------------------------------------------------
static int luasrc_util_SteamIDTo64 (lua_State *L) {
  const char *pIn = luaL_checkstring( L, 1 );
  if ( !Q_strnicmp( pIn, "STEAM_", 6 ) )
    pIn += 6;
  unsigned short nInstance = 0;
  unsigned int nAuthServer = 0, nAccountHalf = 0;
  char cExtra = '\0';
  const int nFields = sscanf( pIn, "%hu:%u:%u%c", &nInstance, &nAuthServer, &nAccountHalf, &cExtra );
  if ( cExtra || nFields < 2 || ( nFields == 2 && nInstance != 1 ) ) {
    lua_pushliteral( L, "0" );
    return 1;
  }

  const uint32 nAccount = nAccountHalf * 2u + nAuthServer;
  const unsigned long long nId64 = 76561197960265728ull + nAccount;
  char szBuf[ 32 ];
  Q_snprintf( szBuf, sizeof( szBuf ), "%llu", nId64 );
  lua_pushstring( L, szBuf );
  return 1;
}

static int luasrc_util_SteamIDFrom64 (lua_State *L) {
  const char *pIn = luaL_checkstring( L, 1 );
  const uint32 nAccount = static_cast<uint32>( V_strtoui64( pIn, NULL, 10 ) );
  char szBuf[ 32 ];
  Q_snprintf( szBuf, sizeof( szBuf ), "STEAM_0:%u:%u", nAccount & 1u, nAccount >> 1 );
  lua_pushstring( L, szBuf );
  return 1;
}

//-----------------------------------------------------------------------------
// util.SharedRandom -- GMod's name for the engine's SharedRandomFloat.
//-----------------------------------------------------------------------------
static int luasrc_util_SharedRandom (lua_State *L) {
  const char *name = luaL_checkstring( L, 1 );
  const float minimum = (float)luaL_checknumber( L, 2 );
  const float maximum = (float)luaL_checknumber( L, 3 );
  int additionalSeed = 0;
  if ( lua_type( L, 4 ) == LUA_TNUMBER ) {
    const double value = lua_tonumber( L, 4 );
    // GMod's x64 binding truncates fractional Lua numbers toward zero.
    // Guard the conversion to reproduce its out-of-range result safely.
    additionalSeed = value >= -2147483648.0 && value < 2147483648.0
      ? static_cast<int>( value ) : (-2147483647 - 1);
  }
  lua_pushnumber( L, SharedRandomFloat( name, minimum, maximum, additionalSeed ) );
  return 1;
}

//-----------------------------------------------------------------------------
// util.AimVector uses horizontal FOV to set the distance to the image plane.
//-----------------------------------------------------------------------------
static int luasrc_util_AimVector (lua_State *L) {
  QAngle viewAng = luaL_checkangle( L, 1 );
  float flFov = (float)luaL_checknumber( L, 2 );
  float flX = (float)luaL_checknumber( L, 3 );
  float flY = (float)luaL_checknumber( L, 4 );
  float flScrW = (float)luaL_checknumber( L, 5 );
  float flScrH = (float)luaL_checknumber( L, 6 );

  float flHalfWidth = flScrW * 0.5f;
  float flDistance = flHalfWidth / tanf( DEG2RAD( flFov ) * 0.5f );

  Vector vecForward, vecRight, vecUp;
  AngleVectors( viewAng, &vecForward, &vecRight, &vecUp );

  Vector vecDir = vecForward * flDistance + vecRight * ( flX - flHalfWidth ) + vecUp * ( flScrH * 0.5f - flY );
  VectorNormalize( vecDir );
  lua_pushvector( L, vecDir );
  return 1;
}

//-----------------------------------------------------------------------------
// util.DistanceToLine( lineStart, lineEnd, pointPos ) -> distance, closest
// point, distance along the line (clamped to the segment).
//-----------------------------------------------------------------------------
static int luasrc_util_DistanceToLine (lua_State *L) {
  Vector vecStart = luaL_checkvector( L, 1 );
  Vector vecEnd = luaL_checkvector( L, 2 );
  Vector vecPoint = luaL_checkvector( L, 3 );

  Vector vecClosest;
  float flT = 0.0f;
  CalcClosestPointOnLineSegment( vecPoint, vecStart, vecEnd, vecClosest, &flT );

  lua_pushnumber( L, vecPoint.DistTo( vecClosest ) );
  lua_pushvector( L, vecClosest );
  lua_pushnumber( L, flT * vecStart.DistTo( vecEnd ) );
  return 3;
}

//-----------------------------------------------------------------------------
// util.IntersectRayWithPlane( rayOrigin, rayDirection, planePosition,
// planeNormal ) -> hit position, parameter along rayDirection -- or nothing.
//-----------------------------------------------------------------------------
static int luasrc_util_IntersectRayWithPlane (lua_State *L) {
  Vector vecOrigin = luaL_checkvector( L, 1 );
  Vector vecDir = luaL_checkvector( L, 2 );
  Vector vecPlanePos = luaL_checkvector( L, 3 );
  Vector vecPlaneNormal = luaL_checkvector( L, 4 );

  const float flT = IntersectRayWithPlane( vecOrigin, vecDir, vecPlaneNormal, vecPlanePos.Dot( vecPlaneNormal ) );
  if ( !( flT > 0.0f ) )
    return 0;

  lua_pushvector( L, vecOrigin + vecDir * flT );
  lua_pushnumber( L, flT );
  return 2;
}

//-----------------------------------------------------------------------------
// util.IntersectRayWithOBB( rayStart, rayDelta, boxOrigin, boxAngles, mins,
// maxs ) -> hit position, world normal, fraction -- or nothing.
//-----------------------------------------------------------------------------
static int luasrc_util_IntersectRayWithOBB (lua_State *L) {
  Vector vecStart = luaL_checkvector( L, 1 );
  Vector vecDelta = luaL_checkvector( L, 2 );
  Vector vecBoxOrigin = luaL_checkvector( L, 3 );
  QAngle angBox = luaL_checkangle( L, 4 );
  Vector vecMins = luaL_checkvector( L, 5 );
  Vector vecMaxs = luaL_checkvector( L, 6 );

  Ray_t ray;
  ray.Init( vecStart, vecStart + vecDelta );
  matrix3x4_t boxToWorld;
  AngleMatrix( angBox, vecBoxOrigin, boxToWorld );
  CBaseTrace trace;
  if ( !IntersectRayWithOBB( ray, boxToWorld, vecMins, vecMaxs, 0.0f, &trace ) )
    return 0;

  lua_pushvector( L, vecStart + vecDelta * trace.fraction );
  lua_pushvector( L, trace.plane.normal );
  lua_pushnumber( L, trace.fraction );
  return 3;
}

//-----------------------------------------------------------------------------
// util.IntersectRayWithSphere( rayOrigin, rayDelta, spherePosition, radius )
// -> entry fraction, exit fraction -- or nothing.
//-----------------------------------------------------------------------------
static int luasrc_util_IntersectRayWithSphere (lua_State *L) {
  Vector vecOrigin = luaL_checkvector( L, 1 );
  Vector vecDelta = luaL_checkvector( L, 2 );
  Vector vecCenter = luaL_checkvector( L, 3 );
  float flRadius = (float)luaL_checknumber( L, 4 );

  float flT1, flT2;
  if ( !IntersectInfiniteRayWithSphere( vecOrigin, vecDelta, vecCenter, flRadius, &flT1, &flT2 ) )
    return 0;

  lua_pushnumber( L, flT1 );
  lua_pushnumber( L, flT2 );
  return 2;
}

//-----------------------------------------------------------------------------
// util.IntersectRayWithTriangle( rayOrigin, rayEnd, triA, triB, triC,
// oneSided ) -> hit position, fraction -- or nothing.
//-----------------------------------------------------------------------------
static int luasrc_util_IntersectRayWithTriangle (lua_State *L) {
  Vector vecOrigin = luaL_checkvector( L, 1 );
  Vector vecEnd = luaL_checkvector( L, 2 );
  Vector vecA = luaL_checkvector( L, 3 );
  Vector vecB = luaL_checkvector( L, 4 );
  Vector vecC = luaL_checkvector( L, 5 );
  bool bOneSided = lua_isboolean( L, 6 ) && lua_toboolean( L, 6 ) != 0;

  Ray_t ray;
  ray.Init( vecOrigin, vecEnd );
  const float flT = IntersectRayWithTriangle( ray, vecA, vecB, vecC, bOneSided );
  if ( !( flT > 0.0f ) )
    return 0;

  lua_pushvector( L, vecOrigin + ray.m_Delta * flT );
  lua_pushnumber( L, flT );
  return 2;
}

//-----------------------------------------------------------------------------
// Axis-aligned box and sphere overlap queries.
//-----------------------------------------------------------------------------
static int luasrc_util_IsBoxIntersectingBox (lua_State *L) {
  Vector a1 = luaL_checkvector( L, 1 ), a2 = luaL_checkvector( L, 2 );
  Vector b1 = luaL_checkvector( L, 3 ), b2 = luaL_checkvector( L, 4 );

  lua_pushboolean( L, a1.x <= b2.x && a2.x >= b1.x &&
                       a1.y <= b2.y && a2.y >= b1.y &&
                       a1.z <= b2.z && a2.z >= b1.z );
  return 1;
}

static int luasrc_util_IsBoxIntersectingSphere (lua_State *L) {
  Vector vecMins = luaL_checkvector( L, 1 ), vecMaxs = luaL_checkvector( L, 2 );
  Vector vecCenter = luaL_checkvector( L, 3 );
  float flRadius = (float)luaL_checknumber( L, 4 );

  Vector vecClamped(
    clamp( vecCenter.x, vecMins.x, vecMaxs.x ),
    clamp( vecCenter.y, vecMins.y, vecMaxs.y ),
    clamp( vecCenter.z, vecMins.z, vecMaxs.z ) );

  lua_pushboolean( L, vecClamped.DistToSqr( vecCenter ) <= flRadius * flRadius );
  return 1;
}

static int luasrc_util_IsSphereIntersectingSphere (lua_State *L) {
  Vector vecCenter1 = luaL_checkvector( L, 1 );
  float flRadius1 = (float)luaL_checknumber( L, 2 );
  Vector vecCenter2 = luaL_checkvector( L, 3 );
  float flRadius2 = (float)luaL_checknumber( L, 4 );

  lua_pushboolean( L, vecCenter1.DistToSqr( vecCenter2 ) <= ( flRadius1 + flRadius2 ) * ( flRadius1 + flRadius2 ) );
  return 1;
}

static int luasrc_util_IsOBBIntersectingOBB (lua_State *L) {
  Vector vecOrigin1 = luaL_checkvector( L, 1 );
  QAngle ang1 = luaL_checkangle( L, 2 );
  Vector vecMins1 = luaL_checkvector( L, 3 ), vecMaxs1 = luaL_checkvector( L, 4 );
  Vector vecOrigin2 = luaL_checkvector( L, 5 );
  QAngle ang2 = luaL_checkangle( L, 6 );
  Vector vecMins2 = luaL_checkvector( L, 7 ), vecMaxs2 = luaL_checkvector( L, 8 );
  float flTolerance = (float)luaL_optnumber( L, 9, 0.0 );

  lua_pushboolean( L, IsOBBIntersectingOBB( vecOrigin1, ang1, vecMins1, vecMaxs1,
                                          vecOrigin2, ang2, vecMins2, vecMaxs2, flTolerance ) );
  return 1;
}

static int luasrc_util_IsPointInCone (lua_State *L) {
  Vector vecPoint = luaL_checkvector( L, 1 );
  Vector vecOrigin = luaL_checkvector( L, 2 );
  Vector vecAxis = luaL_checkvector( L, 3 );
  float flCosine = (float)luaL_checknumber( L, 4 );
  float flLength = (float)luaL_checknumber( L, 5 );

  lua_pushboolean( L, IsPointInCone( vecPoint, vecOrigin, vecAxis, flCosine, flLength ) );
  return 1;
}

static int luasrc_util_IsRayIntersectingRay (lua_State *L) {
  Vector s1 = luaL_checkvector( L, 1 ), e1 = luaL_checkvector( L, 2 );
  Vector s2 = luaL_checkvector( L, 3 ), e2 = luaL_checkvector( L, 4 );

  Ray_t ray1, ray2;
  ray1.Init( s1, e1 );
  ray2.Init( s2, e2 );
  float flS = 0.0f, flT = 0.0f;
  lua_pushboolean( L, IntersectRayWithRay( ray1, ray2, flS, flT ) );
  lua_pushnumber( L, flS );
  lua_pushnumber( L, flT );
  return 3;
}

static int luasrc_util_IsSphereIntersectingCone (lua_State *L) {
  Vector vecCenter = luaL_checkvector( L, 1 );
  float flRadius = (float)luaL_checknumber( L, 2 );
  Vector vecOrigin = luaL_checkvector( L, 3 );
  Vector vecAxis = luaL_checkvector( L, 4 );
  float flSine = (float)luaL_checknumber( L, 5 );
  float flCosine = (float)luaL_checknumber( L, 6 );

  lua_pushboolean( L, IsSphereIntersectingCone( vecCenter, flRadius, vecOrigin, vecAxis, flSine, flCosine ) );
  return 1;
}

//-----------------------------------------------------------------------------
// Model membership uses the engine's per-realm model indices. Model validation
// also loads valid studio models that have not yet been indexed.
static const model_t *OPGM_UtilLoadStudioModel( const char *pName )
{
  const size_t length = Q_strlen( pName );
  if ( (signed char)pName[0] <= ' ' || length < 4 || strchr( pName, '*' ) ||
       V_stristr( pName, ".bsp" ) || V_stricmp( pName + length - 4, ".mdl" ) )
    return NULL;

  int index = modelinfo->GetModelIndex( pName );
  const model_t *model = index != -1 ? modelinfo->GetModel( index ) : NULL;
  if ( !model && HL2SB_UtilModelExistsOnDisk( pName ) )
  {
#ifdef CLIENT_DLL
    model = engine->LoadModel( pName, true );
    if ( model && modelinfo->GetModelType( model ) == mod_studio )
      modelinfo->RegisterDynamicModel( pName, true );
#else
    index = CBaseEntity::PrecacheModel( pName, true );
    if ( index != -1 )
      model = modelinfo->GetModel( index );
#endif
  }

  if ( !model || modelinfo->GetModelType( model ) != mod_studio )
    return NULL;
  const studiohdr_t *header = modelinfo->GetStudiomodel( model );
  return header && header->numbodyparts > 0 ? model : NULL;
}

static int luasrc_util_IsModelLoaded (lua_State *L) {
  const char *pName = luaL_checkstring( L, 1 );
  lua_pushboolean( L, modelinfo->GetModelIndex( pName ) != -1 );
  return 1;
}

static int luasrc_util_IsValidModel (lua_State *L) {
  const char *pName = luaL_checkstring( L, 1 );
  if ( (signed char)pName[0] <= ' ' )
    return 0;
  lua_pushboolean( L, OPGM_UtilLoadStudioModel( pName ) != NULL );
  return 1;
}

static int luasrc_util_IsValidProp (lua_State *L) {
  const char *pName = luaL_checkstring( L, 1 );
  if ( (signed char)pName[0] <= ' ' )
    return 0;
  const model_t *model = V_stristr( pName, "coreball.mdl" ) ? NULL : OPGM_UtilLoadStudioModel( pName );
  const vcollide_t *collision = model ? modelinfo->GetVCollide( model ) : NULL;
  lua_pushboolean( L, collision && collision->solidCount == 1 );
  return 1;
}

static int luasrc_util_IsValidRagdoll (lua_State *L) {
  const char *pName = luaL_checkstring( L, 1 );
  if ( (signed char)pName[0] <= ' ' )
    return 0;
  const model_t *model = OPGM_UtilLoadStudioModel( pName );
  const vcollide_t *collision = model ? modelinfo->GetVCollide( model ) : NULL;
  lua_pushboolean( L, collision && collision->solidCount > 1 );
  return 1;
}

//-----------------------------------------------------------------------------
// Surface properties (IPhysicsSurfaceProps, shared): GetSurfaceIndex /
// GetSurfacePropName / GetSurfaceData.  The sound fields are string-table
// handles resolved through GetString(); unmapped wiki fields get defaults.
//-----------------------------------------------------------------------------
static int luasrc_util_GetSurfaceIndex (lua_State *L) {
  const char *pName = luaL_checkstring( L, 1 );
  lua_pushinteger( L, physprops->GetSurfaceIndex( pName ) );
  return 1;
}

static int luasrc_util_GetSurfacePropName (lua_State *L) {
  const int nIndex = luaL_checkint( L, 1 );
  if ( nIndex < 0 || nIndex >= physprops->SurfacePropCount() )
    return 0;
  lua_pushstring( L, physprops->GetPropName( nIndex ) );
  return 1;
}

static void HL2SB_PushSurfaceSoundField (lua_State *L, const char *pKey, unsigned short nHandle )
{
  const char *pName = ( nHandle != 0xFFFF ) ? physprops->GetString( nHandle ) : NULL;
  lua_pushstring( L, pKey );
  lua_pushstring( L, pName ? pName : "" );
  lua_rawset( L, -3 );
}

static int luasrc_util_GetSurfaceData (lua_State *L) {
  const int nIndex = luaL_checkint( L, 1 );
  if ( nIndex < 0 || nIndex >= physprops->SurfacePropCount() )
    return 0;
  const surfacedata_t *pData = physprops->GetSurfaceData( nIndex );
  if ( !pData ) {
    return 0;
  }

  lua_newtable( L );
  const char *pPropName = physprops->GetPropName( nIndex );
  lua_pushstring( L, "name" );
  lua_pushstring( L, pPropName ? pPropName : "" );
  lua_rawset( L, -3 );

  lua_pushstring( L, "friction" );       lua_pushnumber( L, pData->physics.friction );       lua_rawset( L, -3 );
  lua_pushstring( L, "elasticity" );     lua_pushnumber( L, pData->physics.elasticity );   lua_rawset( L, -3 );
  lua_pushstring( L, "density" );        lua_pushnumber( L, pData->physics.density );      lua_rawset( L, -3 );
  lua_pushstring( L, "thickness" );      lua_pushnumber( L, pData->physics.thickness );    lua_rawset( L, -3 );
  lua_pushstring( L, "dampening" );      lua_pushnumber( L, pData->physics.dampening );    lua_rawset( L, -3 );

  lua_pushstring( L, "reflectivity" );            lua_pushnumber( L, pData->audio.reflectivity );           lua_rawset( L, -3 );
  lua_pushstring( L, "hardnessFactor" );          lua_pushnumber( L, pData->audio.hardnessFactor );         lua_rawset( L, -3 );
  lua_pushstring( L, "roughnessFactor" );         lua_pushnumber( L, pData->audio.roughnessFactor );        lua_rawset( L, -3 );
  lua_pushstring( L, "roughThreshold" );          lua_pushnumber( L, pData->audio.roughThreshold );         lua_rawset( L, -3 );
  lua_pushstring( L, "hardThreshold" );           lua_pushnumber( L, pData->audio.hardThreshold );          lua_rawset( L, -3 );
  lua_pushstring( L, "hardVelocityThreshold" );   lua_pushnumber( L, pData->audio.hardVelocityThreshold );  lua_rawset( L, -3 );

  lua_pushstring( L, "material" );        lua_pushinteger( L, pData->game.material );        lua_rawset( L, -3 );
  lua_pushstring( L, "climbable" );       lua_pushinteger( L, pData->game.climbable );       lua_rawset( L, -3 );
  lua_pushstring( L, "maxSpeedFactor" );  lua_pushnumber( L, pData->game.maxSpeedFactor );   lua_rawset( L, -3 );
  lua_pushstring( L, "jumpFactor" );      lua_pushnumber( L, pData->game.jumpFactor );       lua_rawset( L, -3 );

  HL2SB_PushSurfaceSoundField( L, "stepLeftSound",      pData->sounds.stepleft );
  HL2SB_PushSurfaceSoundField( L, "stepRightSound",     pData->sounds.stepright );
  HL2SB_PushSurfaceSoundField( L, "impactSoftSound",    pData->sounds.impactSoft );
  HL2SB_PushSurfaceSoundField( L, "impactHardSound",    pData->sounds.impactHard );
  HL2SB_PushSurfaceSoundField( L, "scrapeSmoothSound",  pData->sounds.scrapeSmooth );
  HL2SB_PushSurfaceSoundField( L, "scrapeRoughSound",   pData->sounds.scrapeRough );
  HL2SB_PushSurfaceSoundField( L, "bulletImpactSound",  pData->sounds.bulletImpact );
  HL2SB_PushSurfaceSoundField( L, "rollingSound",       pData->sounds.rolling );
  HL2SB_PushSurfaceSoundField( L, "breakSound",         pData->sounds.breakSound );
  HL2SB_PushSurfaceSoundField( L, "strainSound",        pData->sounds.strainSound );
  return 1;
}

//-----------------------------------------------------------------------------
// The shared lists return -1 for a missing name and NULL for a missing ID.
//-----------------------------------------------------------------------------
static int luasrc_util_GetActivityIDByName (lua_State *L) {
  const char *pName = luaL_checkstring( L, 1 );
  lua_pushinteger( L, ActivityList_IndexForName( pName ) );
  return 1;
}

static int OPGM_UtilLookupID( lua_State *L ) {
  const lua_Number value = luaL_checknumber( L, 1 );
  return value > -2147483649.0 && value < 2147483648.0
    ? static_cast<int>( value ) : (-2147483647 - 1);
}

static int luasrc_util_GetActivityNameByID (lua_State *L) {
  lua_pushstring( L, ActivityList_NameForIndex( OPGM_UtilLookupID( L ) ) );
  return 1;
}

static int luasrc_util_GetAnimEventIDByName (lua_State *L) {
  const char *pName = luaL_checkstring( L, 1 );
  lua_pushinteger( L, EventList_IndexForName( pName ) );
  return 1;
}

static int luasrc_util_GetAnimEventNameByID (lua_State *L) {
  lua_pushstring( L, EventList_NameForIndex( OPGM_UtilLookupID( L ) ) );
  return 1;
}

//-----------------------------------------------------------------------------
// util.BlastDamageInfo( dmginfo, origin, radius ) -- spherical RadiusDamage.
//-----------------------------------------------------------------------------
static int luasrc_UTIL_BlastDamageInfo (lua_State *L) {
#ifndef CLIENT_DLL
  CTakeDamageInfo dmgInfo( luaL_checkdamageinfo( L, 1 ) );
  Vector vecOrigin = luaL_checkvector( L, 2 );
  float flRadius = (float)luaL_checknumber( L, 3 );

  if ( g_pGameRules == NULL ) {
    HL2SB_WarnOnce( "blastdamageinfo-norules",
      "util.BlastDamageInfo called with g_pGameRules == NULL (level shutting down?); ignored" );
    return 0;
  }
  if ( !IsFinite( flRadius ) || flRadius < 0.0f || !vecOrigin.IsValid() )
    return 0;

  RadiusDamage( dmgInfo, vecOrigin, flRadius, CLASS_NONE, NULL );
#endif
  return 0;
}

//-----------------------------------------------------------------------------
// util.TraceEntityHull( tracedata, ent ) -- GMod-shape: like TraceHull but the
// hull comes from the entity's unrotated, origin-relative bounds.
//-----------------------------------------------------------------------------
static int luasrc_UTIL_TraceEntityHull (lua_State *L) {
  if ( lua_istable( L, 1 ) ) {
    CBaseEntity *pEntity = luaL_checkentity( L, 2 );
    Vector vecStart, vecEnd;
    int nMask, nCollisionGroup;
    CGameTrace trace;
    CLuaTraceFilter luaFilter;
    luasrc_TraceArgsFromTable( L, &vecStart, &vecEnd, NULL, NULL, &nMask, &nCollisionGroup, luaFilter );
    UTIL_TraceHull( vecStart, vecEnd, pEntity->CollisionProp()->OBBMins(), pEntity->CollisionProp()->OBBMaxs(), nMask, &luaFilter, &trace );

    luaFilter.Release();
    luasrc_PushTraceOutput( L, trace );
    return 1;
  }

  // Source-shape passthrough: hull supplied by the caller.
  UTIL_TraceHull( luaL_checkvector( L, 1 ), luaL_checkvector( L, 2 ), luaL_checkvector( L, 3 ),
                  luaL_checkvector( L, 4 ), luaL_checkint( L, 5 ), lua_toentity( L, 6 ),
                  luaL_checkint( L, 7 ), &luaL_checktrace( L, 8 ) );
  return 0;
}

//-----------------------------------------------------------------------------
// The bundled Steam API does not expose its text filter.
//-----------------------------------------------------------------------------
#ifdef CLIENT_DLL
static int luasrc_util_FilterText (lua_State *L) {
  size_t nLength;
  const char *pIn = luaL_checklstring( L, 1, &nLength );
  lua_pushlstring( L, pIn, nLength );
  return 1;
}
#endif

//-----------------------------------------------------------------------------
// Menu path helpers work with mounted content and preserve search path priority.
//-----------------------------------------------------------------------------
#ifdef CLIENT_DLL
bool OPGM_PushWorkshopPackInfo( lua_State *L, const char *pszPackedPath );

static bool OPGM_UtilMenuRelativePath( const char *pszInput, char ( &szOutput )[MAX_PATH] )
{
  if ( !pszInput[0] || V_IsAbsolutePath( pszInput ) || V_strlen( pszInput ) >= sizeof( szOutput ) )
    return false;
  V_strncpy( szOutput, pszInput, sizeof( szOutput ) );
  return V_RemoveDotSlashes( szOutput );
}

static int luasrc_util_RelativePathToFull (lua_State *L) {
  const char *pInput = luaL_checkstring( L, 1 );
  const char *pMount = luaL_optstring( L, 2, "MOD" );

  char szRelative[MAX_PATH];
  if ( !OPGM_UtilMenuRelativePath( pInput, szRelative ) ) {
    lua_pushnil( L );
    return 1;
  }

  char szFull[ MAX_PATH ];
  const char *pResult = HL2SB_UtilFS()->RelativePathToFullPath( szRelative, pMount, szFull, sizeof( szFull ) );
  if ( !pResult || !pResult[ 0 ] ) {
    lua_pushnil( L );
    return 1;
  }
  lua_pushstring( L, pResult );
  return 1;
}

static int luasrc_util_FullPathToRelative (lua_State *L) {
  const char *pFull = luaL_checkstring( L, 1 );
  const char *pMount = luaL_optstring( L, 2, "MOD" );

  char szRel[ MAX_PATH ];
  if ( !HL2SB_UtilFS()->FullPathToRelativePathEx( pFull, pMount, szRel, sizeof( szRel ) ) || !szRel[ 0 ] ) {
    lua_pushnil( L );
    return 1;
  }
  lua_pushstring( L, szRel );
  return 1;
}

static int OPGM_UtilRelativePathToGMA( lua_State *L )
{
  const char *pszRelative = luaL_checkstring( L, 1 );
  char szRelative[MAX_PATH];
  if ( !OPGM_UtilMenuRelativePath( pszRelative, szRelative ) ) {
    lua_pushnil( L );
    return 1;
  }
  char szFull[MAX_PATH];
  PathTypeQuery_t pathType;
  const char *pszFull = HL2SB_UtilFS()->RelativePathToFullPath( szRelative, "GAME",
    szFull, sizeof( szFull ), FILTER_NONE, &pathType );
  if ( !pszFull || !IS_PACKFILE( pathType ) || !OPGM_PushWorkshopPackInfo( L, pszFull ) )
    lua_pushnil( L );
  return 1;
}

LUALIB_API int luaopen_OPGMMenuUtil( lua_State *L )
{
  static const luaL_Reg functions[] = {
    { "Compress", luasrc_util_Compress },
    { "Decompress", luasrc_util_Decompress },
    { "FullPathToRelative_Menu", luasrc_util_FullPathToRelative },
    { "RelativePathToFull_Menu", luasrc_util_RelativePathToFull },
    { "RelativePathToGMA_Menu", OPGM_UtilRelativePathToGMA },
    { "JSONToTable", luasrc_UTIL_JSONToTable },
    { "TableToJSON", luasrc_UTIL_TableToJSON },
    { "Base64Encode", luasrc_util_Base64Encode },
    { "Base64Decode", luasrc_util_Base64Decode },
    { "AimVector", luasrc_util_AimVector },
    { NULL, NULL },
  };
  luaL_register( L, "util", functions );
  return 1;
}
#endif

// ---------------------------------------------------------------------------
// HL2SB GMod compat: the pooled Lua net message names (see lnet.cpp).  The
// pool is the engine network string table "LuaNetStrings", replicated to
// clients automatically, so both realms resolve identical ids.
// ---------------------------------------------------------------------------

// 0 = not pooled (lutil has no header for the lnet internals; local externs)
unsigned short HL2SB_NetStringToID( const char *pszName );
const char *HL2SB_NetworkIDToString( unsigned short nID );
#ifndef CLIENT_DLL
unsigned short HL2SB_AddNetworkString( const char *pszName );

static int luasrc_util_AddNetworkString (lua_State *L) {
  const char *pName = luaL_checkstring( L, 1 );
  lua_pushinteger( L, HL2SB_AddNetworkString( pName ) );
  return 1;
}
#endif

static int luasrc_util_NetworkStringToID (lua_State *L) {
  const char *pName = luaL_checkstring( L, 1 );
  // reference behavior: 0 when the name was never pooled
  lua_pushinteger( L, HL2SB_NetStringToID( pName ) );
  return 1;
}

static int luasrc_util_NetworkIDToString (lua_State *L) {
  const int nID = OPGM_UtilLookupID( L );
  if ( nID <= 0 || nID >= 0xffff )
    return 0;
  const char *pName = HL2SB_NetworkIDToString( (unsigned short)nID );
  if ( !pName )
    return 0;
  lua_pushstring( L, pName );
  return 1;
}

static const luaL_Reg util_funcs[] = {
  {"TableToJSON",  luasrc_UTIL_TableToJSON},
  {"JSONToTable",  luasrc_UTIL_JSONToTable},
  // HL2SB: pooled Lua net message names (see the block above).
#ifndef CLIENT_DLL
  {"AddNetworkString",    luasrc_util_AddNetworkString},
#endif
  {"NetworkStringToID",   luasrc_util_NetworkStringToID},
  {"NetworkIDToString",   luasrc_util_NetworkIDToString},
  // {"UTIL_VecToYaw",  luasrc_UTIL_VecToYaw},
  {"VecToYaw",  luasrc_UTIL_VecToYaw},
  // {"UTIL_VecToPitch",  luasrc_UTIL_VecToPitch},
  {"VecToPitch",  luasrc_UTIL_VecToPitch},
  // {"UTIL_YawToVector",  luasrc_UTIL_YawToVector},
  {"YawToVector",  luasrc_UTIL_YawToVector},
  {"SharedRandomFloat",  luasrc_SharedRandomFloat},
  {"SharedRandomInt",  luasrc_SharedRandomInt},
  {"SharedRandomVector",  luasrc_SharedRandomVector},
  {"SharedRandomAngle",  luasrc_SharedRandomAngle},
  // {"UTIL_TraceLine",  luasrc_UTIL_TraceLine},
  {"TraceLine",  luasrc_UTIL_TraceLine},
#ifndef CLIENT_DLL
  {"IsInWorld",  luasrc_UTIL_IsInWorld},
#endif
  // {"UTIL_TraceHull",  luasrc_UTIL_TraceHull},
  {"TraceHull",  luasrc_UTIL_TraceHull},
  // {"UTIL_TraceEntity",  luasrc_UTIL_TraceEntity},
  {"TraceEntity",  luasrc_UTIL_TraceEntity},
  // {"UTIL_EntityHasMatchingRootParent",  luasrc_UTIL_EntityHasMatchingRootParent},
  {"EntityHasMatchingRootParent",  luasrc_UTIL_EntityHasMatchingRootParent},
  // {"UTIL_PointContents",  luasrc_UTIL_PointContents},
  {"PointContents",  luasrc_UTIL_PointContents},
  // {"UTIL_TraceModel",  luasrc_UTIL_TraceModel},
  {"TraceModel",  luasrc_UTIL_TraceModel},
  // {"UTIL_ParticleTracer",  luasrc_UTIL_ParticleTracer},
  {"ParticleTracer",  luasrc_UTIL_ParticleTracer},
  {"ParticleTracerEx",  luasrc_UTIL_ParticleTracerEx},
  // {"UTIL_Tracer",  luasrc_UTIL_Tracer},
  {"Tracer",  luasrc_UTIL_Tracer},
  // {"UTIL_IsLowViolence",  luasrc_UTIL_IsLowViolence},
  {"IsLowViolence",  luasrc_UTIL_IsLowViolence},
  // {"UTIL_ShouldShowBlood",  luasrc_UTIL_ShouldShowBlood},
  {"ShouldShowBlood",  luasrc_UTIL_ShouldShowBlood},
  // {"UTIL_BloodDrips",  luasrc_UTIL_BloodDrips},
  {"BloodDrips",  luasrc_UTIL_BloodDrips},
  // {"UTIL_BloodImpact",  luasrc_UTIL_BloodImpact},
  {"BloodImpact",  luasrc_UTIL_BloodImpact},
  // {"UTIL_BloodDecalTrace",  luasrc_UTIL_BloodDecalTrace},
  {"BloodDecalTrace",  luasrc_UTIL_BloodDecalTrace},
  // {"UTIL_DecalTrace",  luasrc_UTIL_DecalTrace},
  {"DecalTrace",  luasrc_UTIL_DecalTrace},
  {"DecalMaterial",  luasrc_UTIL_DecalMaterial},
  {"Decal",  luasrc_UTIL_Decal},
#ifdef CLIENT_DLL
  {"DecalEx", luasrc_UTIL_DecalEx},
  {"RemoveDecalsAt", OPGM_UtilRemoveDecalsAt},
#endif
  // {"UTIL_IsSpaceEmpty",  luasrc_UTIL_IsSpaceEmpty},
  {"IsSpaceEmpty",  luasrc_UTIL_IsSpaceEmpty},
  // {"UTIL_PlayerByIndex",  luasrc_UTIL_PlayerByIndex},
  {"PlayerByIndex",  luasrc_UTIL_PlayerByIndex},
  // HL2SB GMod SWEP compat
  {"PrecacheSound",  luasrc_util_PrecacheSound},
  {"PrecacheModel",  luasrc_util_PrecacheModel},
  {"GetModelInfo",   luasrc_util_GetModelInfo},
  // HL2SB GMod effect compat (lua/effects/*.lua, sprite trails, radius damage)
  {"Effect",  luasrc_UTIL_Effect},
  {"GetModelMeshes", luasrc_util_GetModelMeshes},
#ifdef CLIENT_DLL
  {"GetPixelVisibleHandle", luasrc_UTIL_GetPixelVisibleHandle},
  {"PixelVisible", luasrc_UTIL_PixelVisible},
#endif
  {"SpriteTrail",  luasrc_UTIL_SpriteTrail},
  {"BlastDamage",  luasrc_UTIL_BlastDamage},
  {"ScreenShake",  luasrc_UTIL_ScreenShake},
  // Codecs, SteamID conversion,
  // geometry, surface props, model membership, damage, traces, misc.
  {"Base64Encode",           luasrc_util_Base64Encode},
  {"Base64Decode",           luasrc_util_Base64Decode},
  {"CRC",                    luasrc_util_CRC},
  {"MD5",                    luasrc_util_MD5},
  {"SHA1",                   luasrc_util_SHA1},
  {"SHA256",                 HL2SB_LuaSHA256},
  {"Compress",               luasrc_util_Compress},
  {"Decompress",             luasrc_util_Decompress},
  {"SteamIDTo64",            luasrc_util_SteamIDTo64},
  {"SteamIDFrom64",          luasrc_util_SteamIDFrom64},
  {"SharedRandom",           luasrc_util_SharedRandom},
  {"AimVector",              luasrc_util_AimVector},
  {"DistanceToLine",         luasrc_util_DistanceToLine},
  {"IntersectRayWithPlane",  luasrc_util_IntersectRayWithPlane},
  {"IntersectRayWithOBB",    luasrc_util_IntersectRayWithOBB},
  {"IntersectRayWithSphere", luasrc_util_IntersectRayWithSphere},
  {"IntersectRayWithTriangle", luasrc_util_IntersectRayWithTriangle},
  {"IsBoxIntersectingBox",   luasrc_util_IsBoxIntersectingBox},
  {"IsBoxIntersectingSphere", luasrc_util_IsBoxIntersectingSphere},
  {"IsSphereIntersectingSphere", luasrc_util_IsSphereIntersectingSphere},
  {"IsOBBIntersectingOBB",   luasrc_util_IsOBBIntersectingOBB},
  {"IsPointInCone",          luasrc_util_IsPointInCone},
  {"IsRayIntersectingRay",   luasrc_util_IsRayIntersectingRay},
  {"IsSphereIntersectingCone", luasrc_util_IsSphereIntersectingCone},
  {"IsModelLoaded",          luasrc_util_IsModelLoaded},
  {"IsValidModel",           luasrc_util_IsValidModel},
  {"IsValidProp",            luasrc_util_IsValidProp},
  {"IsValidRagdoll",         luasrc_util_IsValidRagdoll},
  {"GetSurfaceIndex",        luasrc_util_GetSurfaceIndex},
  {"GetSurfacePropName",     luasrc_util_GetSurfacePropName},
  {"GetSurfaceData",         luasrc_util_GetSurfaceData},
  {"GetActivityIDByName",    luasrc_util_GetActivityIDByName},
  {"GetActivityNameByID",    luasrc_util_GetActivityNameByID},
  {"GetAnimEventIDByName",   luasrc_util_GetAnimEventIDByName},
  {"GetAnimEventNameByID",   luasrc_util_GetAnimEventNameByID},
  {"BlastDamageInfo",        luasrc_UTIL_BlastDamageInfo},
  {"TraceEntityHull",        luasrc_UTIL_TraceEntityHull},
#ifdef CLIENT_DLL
  {"FilterText",             luasrc_util_FilterText},
#endif
  {NULL, NULL}
};


/*
** HL2SB: GMod's SysTime() as an ENGINE global, on BOTH realms.
**
** GMod's SysTime() is a high precision monotonic clock in seconds.  HL2SB only
** had the client-side Lua alias in lua/includes/extensions/gmod_globals.lua
** (SysTime = SysTime or RealTime), so on the SERVER SysTime was nil -- which
** silently disabled the undo de-duplication in lua/includes/modules/undo.lua
** ("fail open" then let the twice-dispatched undo run twice, deleting entities
** the first pass had already removed, and crash in server.dll with an execute
** access violation).
**
** Plat_FloatTime() is exactly that clock and exists on both realms.
*/
static int luasrc_SysTime (lua_State *L) {
  lua_pushnumber(L, Plat_FloatTime());
  return 1;
}

/*
** HL2SB GMod compat: CreateSound( entity, sound ) -> CSoundPatch.
**
** The Lua wrapper uses the engine sound-envelope controller for entity-bound
** sounds, including the following addon loop:
**
**     self.LoopSound = CreateSound( self.Owner, Sound( "weapons/nyan/nyan_loop.wav" ) )
**     if ( self.LoopSound ) then self.LoopSound:Play() end
**     ... self.LoopSound:ChangeVolume( 0, 0.1 ) ...
**
** -- was "attempt to call a nil value (global 'CreateSound')" on the first shot.
**
** The first cut of this binding was backed by EmitSound(): a fire-and-forget
** sound that can be re-emitted with SND_CHANGE_VOL / SND_STOP but has no engine
** object behind it.  That is why the addon's loop could never be stopped or
** cross-faded -- and the log shows exactly what it did instead:
**
**     Direct precache of weapons/nyan/nyan_loop.wav
**     Late precache of weapons/nyan/nyan_loop.wav
**
** (one EmitSound per press, no persistent voice).
**
** The channel is now a real voice: a CSoundPatch, created and driven through
** CSoundEnvelopeController.  That is the engine's own looping-sound object (the
** one C_BaseEntity::EmitSound( filter, entindex, EmitSound_t& ) and every
** engine ambient loop is built on), so:
**
**     Play()                  -> controller.Play( patch, volume, pitch )
**     ChangeVolume( v, t )    -> controller.SoundChangeVolume( patch, v, t )
**                                ... a real ramp, i.e. the cross-fade
**     Stop()/Shutdown         -> controller.SoundDestroy( patch )
**
** The Lua channel is a CSoundPatch userdata with a per-object state table.
** The patch is created lazily on the first Play(), destroyed
** by Stop()/Pause()/holster, and forgotten if the owning entity goes away --
** the engine's controller drops a patch whose entity is gone, so touching the
** pointer afterwards would be a use-after-free.
*/
static const char *const kLuaSoundPatch = "CSoundPatch";

static int HL2SB_ChannelIndex( lua_State *L ) {
  lua_getfenv( L, 1 );
  lua_pushvalue( L, 2 );
  lua_rawget( L, -2 );
  if ( lua_isnil( L, -1 ) ) {
    lua_pop( L, 1 );
    luaL_getmetatable( L, kLuaSoundPatch );
    lua_pushvalue( L, 2 );
    lua_rawget( L, -2 );
  }
  return 1;
}

static int HL2SB_ChannelNewIndex( lua_State *L ) {
  lua_getfenv( L, 1 );
  lua_pushvalue( L, 2 );
  lua_pushvalue( L, 3 );
  lua_rawset( L, -3 );
  return 0;
}

#define HL2SB_CHANNEL_FIELD_ENT      "__hl2sb_ent"
#define HL2SB_CHANNEL_FIELD_SOUND    "__hl2sb_sound"
#define HL2SB_CHANNEL_FIELD_VOLUME   "__hl2sb_volume"
#define HL2SB_CHANNEL_FIELD_PITCH    "__hl2sb_pitch"
#define HL2SB_CHANNEL_FIELD_CHANNEL  "__hl2sb_channel"
#define HL2SB_CHANNEL_FIELD_PLAYING  "__hl2sb_playing"
#define HL2SB_CHANNEL_FIELD_PATCH    "__hl2sb_patch"
#define HL2SB_CHANNEL_FIELD_PAUSED   "__hl2sb_paused"
#define HL2SB_CHANNEL_FIELD_LEVEL    "__hl2sb_level"

static CBaseEntity *HL2SB_ChannelEntity( lua_State *L, int nIndex ) {
  lua_getfield( L, nIndex, HL2SB_CHANNEL_FIELD_ENT );
  CBaseEntity *pEntity = lua_toentity( L, -1 );
  lua_pop( L, 1 );
  return pEntity;
}

static CSoundPatch *HL2SB_ChannelPatch( lua_State *L, int nIndex ) {
  lua_getfield( L, nIndex, HL2SB_CHANNEL_FIELD_PATCH );
  CSoundPatch *pPatch = (CSoundPatch *)lua_touserdata( L, -1 );
  lua_pop( L, 1 );
  return pPatch;
}

static void HL2SB_ChannelSetPatch( lua_State *L, int nIndex, CSoundPatch *pPatch ) {
  if ( pPatch != NULL )
    lua_pushlightuserdata( L, pPatch );
  else
    lua_pushnil( L );
  lua_setfield( L, nIndex, HL2SB_CHANNEL_FIELD_PATCH );
}

static bool HL2SB_ChannelBool( lua_State *L, int nIndex, const char *pszField ) {
  lua_getfield( L, nIndex, pszField );
  const bool bValue = lua_toboolean( L, -1 ) != 0;
  lua_pop( L, 1 );
  return bValue;
}

static void HL2SB_ChannelSetBool( lua_State *L, int nIndex, const char *pszField, bool bValue ) {
  lua_pushboolean( L, bValue );
  lua_setfield( L, nIndex, pszField );
}

static float HL2SB_ChannelVolume( lua_State *L, int nIndex ) {
  lua_getfield( L, nIndex, HL2SB_CHANNEL_FIELD_VOLUME );
  const float flVolume = lua_isnumber( L, -1 ) ? (float)lua_tonumber( L, -1 ) : 1.0f;
  lua_pop( L, 1 );
  return flVolume;
}

static void HL2SB_ChannelSetVolume( lua_State *L, int nIndex, float flVolume ) {
  lua_pushnumber( L, flVolume );
  lua_setfield( L, nIndex, HL2SB_CHANNEL_FIELD_VOLUME );
}

static int HL2SB_ChannelAudioChannel( lua_State *L, int nIndex ) {
  lua_getfield( L, nIndex, HL2SB_CHANNEL_FIELD_CHANNEL );
  const int nChannel = lua_isnumber( L, -1 ) ? (int)lua_tointeger( L, -1 ) : CHAN_STATIC;
  lua_pop( L, 1 );
  return nChannel;
}

/*
** The engine's own looping voice for this channel, created on demand.  Returns
** NULL when the owning entity or the sound name is gone -- every caller treats
** that as "nothing to hear".
*/
static CSoundPatch *HL2SB_ChannelEnsurePatch( lua_State *L, int nIndex ) {
  // The entity is checked FIRST: the engine's controller drops a CSoundPatch
  // whose entity is gone (CSoundPatch::Update -> "Removing CSoundPatch with NULL
  // EHandle"), so a stored pointer can already be freed and must be forgotten
  // without touching it.
  CBaseEntity *pEntity = HL2SB_ChannelEntity( L, nIndex );
  if ( pEntity == NULL ) {
    // The risk branch the crash hunt cares about: the owner entity died (or the
    // weapon was dropped) while this channel still owned a live CSoundPatch.
    // CSoundControllerImp::SystemUpdate() removes such a patch from its update
    // list WITHOUT deleting it (soundenvelope.cpp:500-513, 920-928), so the
    // pointer is stale-but-allocated; touching it would be a latent
    // use-after-free the moment anything else frees or reuses that block.  Drop
    // it, never dereference it, and say so once.
    if ( HL2SB_ChannelPatch( L, nIndex ) != NULL ) {
      HL2SB_WarnOnce( "channel-owner-gone",
        "CreateSound channel: owner entity went away with a live CSoundPatch; the pointer is dropped unused (the engine leaves such patches allocated)" );
    }
    HL2SB_ChannelSetPatch( L, nIndex, NULL );
    HL2SB_ChannelSetBool( L, nIndex, HL2SB_CHANNEL_FIELD_PLAYING, false );
    return NULL;
  }

  CSoundPatch *pPatch = HL2SB_ChannelPatch( L, nIndex );
  if ( pPatch != NULL )
    return pPatch;

  lua_getfield( L, nIndex, HL2SB_CHANNEL_FIELD_SOUND );
  const char *pszSound = lua_isstring( L, -1 ) ? lua_tostring( L, -1 ) : NULL;
  lua_pop( L, 1 );

  if ( pszSound == NULL || pszSound[0] == '\0' )
    return NULL;

  // The server refuses to start a wave SV_StartSound has not been told about
  // (the log is full of "SV_StartSound: weapons/nyan/nya2.wav not precached"),
  // so a raw wave name has to be registered before the patch can start.  This
  // is the same call EmitSound makes, hence the same once-per-channel
  // "Direct precache of ..." line the first cut produced.
#ifndef CLIENT_DLL
  // HL2SB: same "ask once per name" cache as util.PrecacheSound -- the addon
  // creates this channel on every deploy and every first shot, and each create
  // used to re-run the engine's precache query.
  if ( !HL2SB_PrecacheLuaSoundFile( pszSound ) && !enginesound->IsSoundPrecached( pszSound ) &&
       HL2SB_PrecacheOnce( pszSound ) )
    CBaseEntity::PrecacheScriptSound( pszSound );
#endif

  CPASAttenuationFilter soundFilter( pEntity, pszSound );
#ifdef CLIENT_DLL
  soundFilter.UsePredictionRules();
#endif

  pPatch = CSoundEnvelopeController::GetController().SoundCreate(
             soundFilter, pEntity->entindex(), HL2SB_ChannelAudioChannel( L, nIndex ),
             pszSound, SNDLVL_NORM );

  if ( pPatch != NULL ) {
    HL2SB_ChannelSetPatch( L, nIndex, pPatch );
    lua_getfield( L, nIndex, HL2SB_CHANNEL_FIELD_LEVEL );
    if ( lua_isnumber( L, -1 ) )
      HL2SB_SoundPatchSetSoundLevel( pPatch, (soundlevel_t)(int)lua_tonumber( L, -1 ) );
    lua_pop( L, 1 );
  }

  return pPatch;
}

/*
** Stops the voice and forgets it.  Destroying the patch is what actually stops
** the loop (the first cut's SND_STOP re-emit did not), so the next Play()
** creates a fresh one.  When the entity is gone the engine has already taken the
** patch away and it must NOT be touched again.
*/
static void HL2SB_ChannelShutdown( lua_State *L, int nIndex ) {
  CSoundPatch *pPatch = HL2SB_ChannelPatch( L, nIndex );

  if ( pPatch != NULL ) {
    if ( HL2SB_ChannelEntity( L, nIndex ) != NULL ) {
      CSoundEnvelopeController::GetController().SoundDestroy( pPatch );
    } else {
      // Never touch a patch whose owner is gone (see HL2SB_ChannelEnsurePatch):
      // the controller has already dropped it, and SoundDestroy() would be the
      // use-after-free.  Forget it instead -- the engine's own comment
      // (soundenvelope.cpp:511) admits these leak.
      HL2SB_WarnOnce( "channel-shutdown-owner-gone",
        "CreateSound channel Stop(): owner entity already gone; the CSoundPatch handle was dropped instead of destroyed" );
    }

    HL2SB_ChannelSetPatch( L, nIndex, NULL );
  }

  HL2SB_ChannelSetBool( L, nIndex, HL2SB_CHANNEL_FIELD_PLAYING, false );
}

static int luasrc_Channel_GetSoundLevel (lua_State *L) {
  luaL_checkudata( L, 1, kLuaSoundPatch );
  CSoundPatch *patch = HL2SB_ChannelEnsurePatch( L, 1 );
  if ( !patch ) return 0;
  lua_pushnumber( L, HL2SB_SoundPatchGetSoundLevel( patch ) );
  return 1;
}

static int luasrc_Channel_GetSoundName (lua_State *L) {
  luaL_checkudata( L, 1, kLuaSoundPatch );
  lua_getfield( L, 1, HL2SB_CHANNEL_FIELD_SOUND );
  return lua_type( L, -1 ) == LUA_TSTRING ? 1 : 0;
}

static int luasrc_Channel_SetSoundLevel (lua_State *L) {
  luaL_checkudata( L, 1, kLuaSoundPatch );
  const double flLevel = luaL_checknumber( L, 2 );
  // Match the reference's signed 32-bit truncation, including invalid inputs.
  const int nSoundLevel = ( flLevel > -2147483649.0 && flLevel < 2147483648.0 )
    ? (int)flLevel : (-2147483647 - 1);

  lua_pushinteger( L, nSoundLevel );
  lua_setfield( L, 1, HL2SB_CHANNEL_FIELD_LEVEL );

  CSoundPatch *pPatch = HL2SB_ChannelPatch( L, 1 );
  if ( pPatch != NULL && HL2SB_ChannelEntity( L, 1 ) != NULL )
    HL2SB_SoundPatchSetSoundLevel( pPatch, (soundlevel_t)nSoundLevel );

  return 0;
}

static int luasrc_Channel_Play (lua_State *L) {
  luaL_checkudata( L, 1, kLuaSoundPatch );

  CSoundPatch *pPatch = HL2SB_ChannelEnsurePatch( L, 1 );
  if ( pPatch == NULL ) {
    lua_pushboolean( L, false );
    return 1;
  }

  // ARC9 calls Play every Think while a loop is active. The controller's
  // Play resets the pitch and volume envelopes even for a playing patch.
  if ( !HL2SB_SoundPatchIsPlaying( pPatch ) ) {
    lua_getfield( L, 1, HL2SB_CHANNEL_FIELD_PITCH );
    const float flPitch = lua_isnumber( L, -1 ) ? (float)lua_tonumber( L, -1 ) : PITCH_NORM;
    lua_pop( L, 1 );
    const float flStartPitch = IsFinite( flPitch ) ? clamp( flPitch, 0.0f, 255.0f ) : PITCH_NORM;
    CSoundEnvelopeController::GetController().Play( pPatch, HL2SB_ChannelVolume( L, 1 ), flStartPitch );
  }
  HL2SB_ChannelSetBool( L, 1, HL2SB_CHANNEL_FIELD_PLAYING, true );
  HL2SB_ChannelSetBool( L, 1, HL2SB_CHANNEL_FIELD_PAUSED, false );

  lua_pushboolean( L, true );
  return 1;
}

/*
** HL2SB GMod compat: CSoundPatch:PlayEx( volume, pitch ) -- GMod's one-shot
** "play at this volume and pitch" (wiki).  hl1sweps' tau cannon charges its
** loop with PlayEx( 0.7, 110 ).  The channel keeps the volume for later
** ChangeVolume ramps; the pitch goes straight at the envelope controller so
** the first frame already sounds charged instead of snapping afterwards.
*/
static int luasrc_Channel_PlayEx (lua_State *L) {
  luaL_checkudata( L, 1, kLuaSoundPatch );
  const float flVolume = (float)luaL_optnumber( L, 2, 1.0f );
  const float flPitch = (float)luaL_optnumber( L, 3, (double)PITCH_NORM );

  CSoundPatch *pPatch = HL2SB_ChannelEnsurePatch( L, 1 );
  if ( pPatch == NULL ) {
    lua_pushboolean( L, false );
    return 1;
  }

  HL2SB_ChannelSetVolume( L, 1, flVolume );
  CSoundEnvelopeController::GetController().Play( pPatch, flVolume, flPitch );
  HL2SB_ChannelSetBool( L, 1, HL2SB_CHANNEL_FIELD_PLAYING, true );
  HL2SB_ChannelSetBool( L, 1, HL2SB_CHANNEL_FIELD_PAUSED, false );

  lua_pushboolean( L, true );
  return 1;
}

static int luasrc_Channel_Stop (lua_State *L) {
  luaL_checkudata( L, 1, kLuaSoundPatch );
  HL2SB_ChannelShutdown( L, 1 );
  HL2SB_ChannelSetBool( L, 1, HL2SB_CHANNEL_FIELD_PAUSED, false );
  return 0;
}

static int luasrc_Channel_Pause (lua_State *L) {
  luaL_checkudata( L, 1, kLuaSoundPatch );
  HL2SB_ChannelShutdown( L, 1 );
  HL2SB_ChannelSetBool( L, 1, HL2SB_CHANNEL_FIELD_PAUSED, true );
  return 0;
}

static int luasrc_Channel_SetVolume (lua_State *L) {
  luaL_checkudata( L, 1, kLuaSoundPatch );
  const float flVolume = (float)luaL_checknumber( L, 2 );
  HL2SB_ChannelSetVolume( L, 1, flVolume );

  CSoundPatch *pPatch = HL2SB_ChannelPatch( L, 1 );
  if ( pPatch != NULL && HL2SB_ChannelEntity( L, 1 ) != NULL )
    CSoundEnvelopeController::GetController().SoundChangeVolume( pPatch, flVolume, 0.0f );

  return 0;
}

/*
** GMod's cross-fade: ChangeVolume( volume, time ) ramps over `time` seconds.
** CSoundPatch::ChangeVolume is exactly that ramp, so the nyan gun's
** "loop up on fire, loop down on release" finally works.
*/
static int luasrc_Channel_ChangeVolume (lua_State *L) {
  luaL_checkudata( L, 1, kLuaSoundPatch );
  const float flVolume = (float)luaL_checknumber( L, 2 );
  const float flDeltaTime = (float)luaL_optnumber( L, 3, 0.0f );
  if ( !IsFinite( flVolume ) || !IsFinite( flDeltaTime ) )
    return 0;

  HL2SB_ChannelSetVolume( L, 1, flVolume );

  CSoundPatch *pPatch = HL2SB_ChannelPatch( L, 1 );
  if ( pPatch != NULL && HL2SB_ChannelEntity( L, 1 ) != NULL )
    CSoundEnvelopeController::GetController().SoundChangeVolume( pPatch, flVolume, flDeltaTime );

  return 0;
}

static void HL2SB_ChannelChangePitch( lua_State *L, float flPitch, float flDeltaTime ) {
  // Retain settings applied before the first Play creates the native patch.
  lua_pushnumber( L, flPitch );
  lua_setfield( L, 1, HL2SB_CHANNEL_FIELD_PITCH );
  CSoundPatch *pPatch = HL2SB_ChannelPatch( L, 1 );
  if ( pPatch != NULL && HL2SB_ChannelEntity( L, 1 ) != NULL )
    CSoundEnvelopeController::GetController().SoundChangePitch( pPatch, flPitch, flDeltaTime );
}

static int luasrc_Channel_SetPitch (lua_State *L) {
  luaL_checkudata( L, 1, kLuaSoundPatch );
  const float flPitch = (float)luaL_checknumber( L, 2 );
  if ( IsFinite( flPitch ) )
    HL2SB_ChannelChangePitch( L, clamp( flPitch, 0.0f, 255.0f ), 0.0f );
  return 0;
}

static int luasrc_Channel_IsPlaying (lua_State *L) {
  luaL_checkudata( L, 1, kLuaSoundPatch );

  if ( HL2SB_ChannelEntity( L, 1 ) == NULL ) {
    lua_pushboolean( L, false );
    return 1;
  }

  lua_pushboolean( L, HL2SB_ChannelBool( L, 1, HL2SB_CHANNEL_FIELD_PLAYING ) );
  return 1;
}

// GMod CSoundPatch:ChangePitch( pitch, time )
static int luasrc_Channel_ChangePitch (lua_State *L) {
  luaL_checkudata( L, 1, kLuaSoundPatch );
  const float flPitch = (float)luaL_checknumber( L, 2 );
  const float flDeltaTime = (float)luaL_optnumber( L, 3, 0.0f );

  if ( IsFinite( flPitch ) && IsFinite( flDeltaTime ) )
    HL2SB_ChannelChangePitch( L, clamp( flPitch, 0.0f, 255.0f ), flDeltaTime );

  return 0;
}

// GMod CSoundPatch:FadeOut( seconds ) -- ramp to 0 then Stop.
static int luasrc_Channel_FadeOut (lua_State *L) {
  luaL_checkudata( L, 1, kLuaSoundPatch );
  const float flSeconds = (float)luaL_optnumber( L, 2, 0.5f );

  CSoundPatch *pPatch = HL2SB_ChannelPatch( L, 1 );
  if ( pPatch != NULL && HL2SB_ChannelEntity( L, 1 ) != NULL ) {
    float flDur = flSeconds;
    if ( flDur < 0.01f ) flDur = 0.01f;
    CSoundEnvelopeController::GetController().SoundChangeVolume( pPatch, 0.0f, flDur );
  }

  HL2SB_ChannelSetVolume( L, 1, 0.0f );
  return 0;
}

// GMod CSoundPatch:IsFinished() -- not playing and not paused = finished.
static int luasrc_Channel_IsFinished (lua_State *L) {
  luaL_checkudata( L, 1, kLuaSoundPatch );
  bool bPlaying = HL2SB_ChannelBool( L, 1, HL2SB_CHANNEL_FIELD_PLAYING );
  bool bPaused  = HL2SB_ChannelBool( L, 1, HL2SB_CHANNEL_FIELD_PAUSED );
  bool bValid   = ( HL2SB_ChannelEntity( L, 1 ) != NULL );
  lua_pushboolean( L, bValid && !bPlaying && !bPaused );
  return 1;
}

static int luasrc_Channel_IsPaused (lua_State *L) {
  luaL_checkudata( L, 1, kLuaSoundPatch );
  lua_pushboolean( L, HL2SB_ChannelBool( L, 1, HL2SB_CHANNEL_FIELD_PAUSED ) );
  return 1;
}

static int luasrc_Channel_IsValid (lua_State *L) {
  luaL_checkudata( L, 1, kLuaSoundPatch );
  lua_pushboolean( L, HL2SB_ChannelEntity( L, 1 ) != NULL );
  return 1;
}

static int luasrc_Channel_GetVolume (lua_State *L) {
  luaL_checkudata( L, 1, kLuaSoundPatch );
  lua_pushnumber( L, HL2SB_ChannelVolume( L, 1 ) );
  return 1;
}

static int luasrc_Channel_GetPitch (lua_State *L) {
  luaL_checkudata( L, 1, kLuaSoundPatch );

  CSoundPatch *pPatch = HL2SB_ChannelPatch( L, 1 );
  if ( pPatch != NULL && HL2SB_ChannelEntity( L, 1 ) != NULL ) {
    lua_pushnumber( L, CSoundEnvelopeController::GetController().SoundGetPitch( pPatch ) );
    return 1;
  }

  lua_pushnumber( L, PITCH_NORM );
  return 1;
}

static int luasrc_Channel_NoOp (lua_State *L) {
  return 0;
}

static int luasrc_Channel_Zero (lua_State *L) {
  lua_pushnumber( L, 0 );
  return 1;
}

static int luasrc_Channel_False (lua_State *L) {
  lua_pushboolean( L, false );
  return 1;
}

static int luasrc_CreateSound (lua_State *L) {
  const char *pszSound = luaL_checkstring( L, 2 );

  /* HL2SB (2026-10-07): GMod's CreateSound NEVER answers nil -- a channel it
  ** cannot back (owner gone, file missing) comes back as an invalid channel
  ** whose methods fail softly, and scripts only ever guard with
  ** "if not self.ChargeSound then ... end".  The old nil return made every
  ** copy that could not create the voice yet store nil, and the first
  ** ChargeSound:Stop()/ChangePitch() on that copy died with "attempt to index
  ** a nil value (field 'ChargeSound')" on every think (hl1sweps tau cannon).
  ** The entity/sound are stored anyway: the patch is still created lazily by
  ** Play/PlayEx once the owner answers, and until then every method takes the
  ** same no-patch soft-fail path. */
  lua_newuserdata( L, 1 );
  luaL_getmetatable( L, kLuaSoundPatch );
  lua_setmetatable( L, -2 );
  lua_newtable( L );

  lua_pushvalue( L, 1 );
  lua_setfield( L, -2, HL2SB_CHANNEL_FIELD_ENT );

  lua_pushstring( L, pszSound );
  lua_setfield( L, -2, HL2SB_CHANNEL_FIELD_SOUND );

  lua_pushnumber( L, 1.0f );
  lua_setfield( L, -2, HL2SB_CHANNEL_FIELD_VOLUME );

  lua_pushinteger( L, CHAN_STATIC );
  lua_setfield( L, -2, HL2SB_CHANNEL_FIELD_CHANNEL );

  lua_pushboolean( L, false );
  lua_setfield( L, -2, HL2SB_CHANNEL_FIELD_PLAYING );

  lua_pushboolean( L, false );
  lua_setfield( L, -2, HL2SB_CHANNEL_FIELD_PAUSED );

  lua_pushnil( L );
  lua_setfield( L, -2, HL2SB_CHANNEL_FIELD_PATCH );

  lua_setfenv( L, -2 );
  return 1;
}

static void HL2SB_OpenSoundPatch( lua_State *L ) {
  luaL_newmetatable( L, kLuaSoundPatch );
  lua_pushstring( L, kLuaSoundPatch ); lua_setfield( L, -2, "MetaName" );
  lua_pushinteger( L, 30 ); lua_setfield( L, -2, "MetaID" ); // TYPE_SOUND
  static const luaL_Reg methods[] = {
    { "__index",      HL2SB_ChannelIndex },
    { "__newindex",   HL2SB_ChannelNewIndex },
    { "__gc",         luasrc_Channel_Stop },
    { "Play",         luasrc_Channel_Play },
    { "PlayEx",       luasrc_Channel_PlayEx },  /* HL2SB: GMod's PlayEx( volume, pitch ) */
    { "Stop",         luasrc_Channel_Stop },
    { "Pause",        luasrc_Channel_Pause },
    { "SetVolume",    luasrc_Channel_SetVolume },
    { "SetSoundLevel", luasrc_Channel_SetSoundLevel },
    { "GetSoundLevel", luasrc_Channel_GetSoundLevel },
    { "GetSoundName",  luasrc_Channel_GetSoundName },
    { "ChangeVolume", luasrc_Channel_ChangeVolume },
    { "GetVolume",    luasrc_Channel_GetVolume },
    { "SetPitch",     luasrc_Channel_SetPitch },
    { "GetPitch",     luasrc_Channel_GetPitch },
    { "IsPlaying",    luasrc_Channel_IsPlaying },
    { "IsPaused",     luasrc_Channel_IsPaused },
    { "IsFinished",   luasrc_Channel_IsFinished },
    { "IsValid",      luasrc_Channel_IsValid },
    { "FadeOut",      luasrc_Channel_FadeOut },
    { "ChangePitch",  luasrc_Channel_ChangePitch },
    { "Is3D",         luasrc_Channel_False },
    { "GetTime",      luasrc_Channel_Zero },
    { "GetState",     luasrc_Channel_Zero },
    { "GetPlaybackRate", luasrc_Channel_Zero },
    /* Accepted and ignored: the seeking / spatialisation / looping controls a
    ** GMod script may poke at.  A CSoundPatch loops or not by its own wave, and
    ** nothing in the addon path uses them. */
    { "SetTime",      luasrc_Channel_NoOp },
    { "SetPlaybackRate", luasrc_Channel_NoOp },
    { "EnableLooping", luasrc_Channel_NoOp },
    { "Set3DPosition", luasrc_Channel_NoOp },
    { "SetPos",       luasrc_Channel_NoOp },
    { NULL, NULL },
  };
  luaL_register( L, NULL, methods );
  lua_pop( L, 1 );
}

LUALIB_API int luaopen_UTIL_shared (lua_State *L) {
#ifdef CLIENT_DLL
  OPGM_RegisterPixelVis( L );
#endif
  // luaL_register(L, "_G", util_funcs);
  luaL_register(L, "util", util_funcs);

  lua_pushcfunction(L, luasrc_SysTime);
  lua_setglobal(L, "SysTime");

  HL2SB_OpenSoundPatch( L );
  lua_pushcfunction(L, luasrc_CreateSound);
  lua_setglobal(L, "CreateSound");

  return 1;
}

