//========== HL2SB ===========//
//
// Purpose: Lua `net` library - server<->client messaging.
//
//          Reference behavior: Garry's Mod's net library.  Every message is a
//          self-contained buffer of [16-bit pooled name id][payload bits] and
//          every send is one immediate engine call - there is no queue and no
//          per-frame rate limiting anywhere in the chain.
//
//          Transport per realm:
//
//          client -> server : dedicated reliable engine packet
//            (clc_LuaNetMessage, see protocol.h).  net.SendToServer hands the
//            buffer to IVEngineClient::SendLuaNetMessage; the server routes it
//            through IServerGameClients::ProcessLuaNetMessage back into this
//            file, which calls Lua's net.Incoming( length, player ).
//
//          server -> client : variable-sized usermessage "LuaNet"
//            (payload = the same [id][payload] layout).  The client hook also
//            ends in Lua net.Incoming( length ).
//
//          Message names are pooled in the engine network string table
//          "LuaNetStrings" (created server side in gameinterface.cpp), which
//          replicates to clients automatically - util.AddNetworkString on the
//          server and net.Start on both realms resolve ids through it, so an
//          unpooled name raises the same error the reference implementation
//          raises.
//
//          The Lua side (includes/extensions/net.lua) mirrors the reference
//          structure: net.Receive stores into net.Receivers (lowercased names)
//          and the default net.Incoming reads the header and dispatches; both
//          are plain Lua and can be overridden by scripts.
//
//===========================================================================//

#include "cbase.h"
#include "lua.hpp"
#include "luasrclib.h"
#include "lbaseentity_shared.h"
#include "lbaseplayer_shared.h"
#include "lauxlib.h"
#include "luamanager.h"
#include "hl2sb_lua_errors.h"
#include "mathlib/lvector.h"
#include "mathlib/vmatrix.h"
#include "mathlib/lvmatrix.h"
#include <lColor.h>
#include "usermessages.h"
#include "tier1/bitbuf.h"
#include "inetchannelinfo.h"

static void HL2SB_RegisterNetConstants( lua_State *L )
{
    static const struct { const char *name; int value; } types[] = {
        { "TYPE_NIL", 0 }, { "TYPE_BOOL", 1 }, { "TYPE_LIGHTUSERDATA", 2 },
        { "TYPE_NUMBER", 3 }, { "TYPE_STRING", 4 }, { "TYPE_TABLE", 5 },
        { "TYPE_FUNCTION", 6 }, { "TYPE_USERDATA", 7 }, { "TYPE_THREAD", 8 },
        { "TYPE_ENTITY", 9 }, { "TYPE_VECTOR", 10 }, { "TYPE_ANGLE", 11 },
        { "TYPE_MATRIX", 29 }, { "TYPE_COLOR", 255 }
    };
    for ( int i = 0; i < ARRAYSIZE( types ); ++i )
    {
        lua_pushinteger( L, types[i].value );
        lua_setglobal( L, types[i].name );
    }
    lua_pushinteger( L, MAX_EDICT_BITS );
    lua_setglobal( L, "MAX_EDICT_BITS" );
    int playerBits = 0;
    for ( unsigned int limit = ABSOLUTE_PLAYER_LIMIT; limit; limit >>= 1 ) ++playerBits;
    lua_pushinteger( L, playerBits );
    lua_setglobal( L, "MAX_PLAYER_BITS" );
}

// HL2SB GMod compat: color support for net.WriteColor
// HL2SB GMod compat (2026-09-25): net.WriteTable / net.ReadTable reuse the
// util.TableToJSON / util.JSONToTable implementations (local extern per the
// "don't touch headers for one consumer" rule).
int luasrc_UTIL_TableToJSON( lua_State *L );
int luasrc_UTIL_JSONToTable( lua_State *L );

// HL2SB (2026-12-09): entity userdata test shared with the entity bindings
// (local extern per the "don't touch headers for one consumer" rule) - the
// recipient dispatch below has to tell a NULL / stale entity from a real one
// without dereferencing an unrelated userdata.
bool HL2SB_IsEntityUserdata( lua_State *L, int index );

#ifdef CLIENT_DLL
#include "c_baseentity.h"
#include "networkstringtable_clientdll.h"
#else
#include "recipientfilter.h"
#include "igameevents.h"
#include "player.h"
#include "networkstringtable_gamedll.h"
#include "lrecipientfilter.h"
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

// The global Lua state (declared extern in luamanager.h).  On the client this
// is the shared client lua_State used by the HUD hooks.
extern lua_State *L;
extern ConVar hl2sb_dev_msgs;

// Reference behavior: GMod allocates a 64 kB buffer for every net message and
// caps net.WriteData at 65536 / net.ReadData at 65535 bytes.
#define HL2SB_NET_MAX_SIZE		65536
// Bits on the wire taken by the pooled name id.
#define HL2SB_NET_HEADER_BITS	16

// The pooled id zero is reserved. Use it to carry the native LuaCmd envelope
// over our existing reliable, ordered LuaNet transport on the local host.
static const int kLuaCmdType = 5;
static const int kLuaCmdBufferSize = 0x1800;

//-----------------------------------------------------------------------------
// Shared: the pooled message-name table ("LuaNetStrings").
//
// Lua-visible ids are (string table index + 1) so that 0 can mean "unknown
// name"; the raw index values never leave this file except inside messages.
//-----------------------------------------------------------------------------

static INetworkStringTable *Net_NameTable( void )
{
	return networkstringtable ? networkstringtable->FindTable( "LuaNetStrings" ) : NULL;
}

// 0 = not pooled (client realm only sees names the server has added)
unsigned short HL2SB_NetStringToID( const char *pszName )
{
	INetworkStringTable *pTable = Net_NameTable();
	if ( !pTable || !pszName || !pszName[0] )
		return 0;

	int iIndex = pTable->FindStringIndex( pszName );
	if ( iIndex == INVALID_STRING_INDEX )
		return 0;

	return (unsigned short)( iIndex + 1 );
}

// NULL = unknown id
const char *HL2SB_NetworkIDToString( unsigned short nID )
{
	if ( nID == 0 )
		return NULL;

	INetworkStringTable *pTable = Net_NameTable();
	if ( !pTable )
		return NULL;

	int iIndex = (int)nID - 1;
	if ( iIndex < 0 || iIndex >= pTable->GetNumStrings() )
		return NULL;

	return pTable->GetString( iIndex );
}

// Server: pools the name and returns its id.  Client realm: names can only be
// pooled by the server, so this resolves an already-replicated name and fails
// (0) otherwise - the shared builtin content calls this on both realms.
unsigned short HL2SB_AddNetworkString( const char *pszName )
{
	INetworkStringTable *pTable = Net_NameTable();
	if ( !pTable || !pszName || !pszName[0] )
		return 0;

	int iIndex = pTable->FindStringIndex( pszName );
	if ( iIndex != INVALID_STRING_INDEX )
		return (unsigned short)( iIndex + 1 );

#ifdef CLIENT_DLL
	return 0;
#else
	// GMod reserves ID zero in its 4096-slot table. Our wire IDs already
	// add one, so leave the last slot unused instead of shifting old IDs.
	if ( pTable->GetNumStrings() >= pTable->GetMaxStrings() - 1 )
	{
		Warning( "Table networkstring is full, can't add %s\n", pszName );
		return 0;
	}
	iIndex = pTable->AddString( true, pszName );
	if ( iIndex < 0 || iIndex == INVALID_STRING_INDEX )
		return 0;
	if ( hl2sb_dev_msgs.GetBool() && gpGlobals && gpGlobals->maxClients == 1 && UTIL_GetLocalPlayer() != NULL )
		Msg( "[HL2SB] net pool SERVER add '%s' id=%d tick=%d time=%.6f\n",
			pszName, iIndex + 1, gpGlobals->tickcount, gpGlobals->curtime );
	return (unsigned short)( iIndex + 1 );
#endif
}

// net.ReadHeader() -> the 16-bit id the message leads with
static int net_ReadHeader( lua_State *L );

// bf_read of the message currently being dispatched (NULL outside dispatch)
#ifdef CLIENT_DLL
static bf_read *g_pNetRead = NULL;
#else
static bf_read *g_pNetReadSv = NULL;
#endif

static bf_read *Net_GetRead( void )
{
#ifdef CLIENT_DLL
	return g_pNetRead;
#else
	return g_pNetReadSv;
#endif
}

static bf_read *Net_GetRead( lua_State *L, int requestedBits )
{
	bf_read *reader = Net_GetRead();
	if ( reader && requestedBits > reader->GetNumBitsLeft() )
		HL2SB_ReportLuaStrictIssue( L, "Trying to read more data (%i bit) than the net message has left (%i bits)!\n",
			requestedBits, reader->GetNumBitsLeft() );
	return reader;
}

static void Net_SetRead( bf_read *pRead )
{
#ifdef CLIENT_DLL
	g_pNetRead = pRead;
#else
	g_pNetReadSv = pRead;
#endif
}

static int net_ReadHeader( lua_State *L )
{
	bf_read *pRead = Net_GetRead( L, HL2SB_NET_HEADER_BITS );
	if ( !pRead )
	{
		lua_pushinteger( L, 0 );
		return 1;
	}

	// reference behavior: the header is the 16-bit pooled name id
	lua_pushinteger( L, (lua_Integer)pRead->ReadUBitLong( HL2SB_NET_HEADER_BITS ) );
	return 1;
}

static int Net_UIntBitCount( lua_State *L, int arg )
{
	const lua_Integer bits = luaL_optinteger( L, arg, 32 );
	luaL_argcheck( L, bits >= 0 && bits <= 32, arg, "bit count must be between 0 and 32" );
	return static_cast<int>( bits );
}

static int net_ReadUInt( lua_State *L )
{
	const int bits = Net_UIntBitCount( L, 1 );
	bf_read *pRead = Net_GetRead( L, bits );
	// ARC9 can calculate a zero-bit width for an empty attachment registry.
	lua_pushinteger( L, pRead && bits ? static_cast<lua_Integer>( pRead->ReadUBitLong( bits ) ) : 0 );
	return 1;
}

static int net_ReadString( lua_State *L )
{
	bf_read *pRead = Net_GetRead( L, 8 );
	if ( !pRead )
	{
		lua_pushliteral( L, "" );
		return 1;
	}

	// ReadString consumes the zero terminator, even when the field starts at
	// a bit offset. A message-sized scratch buffer avoids truncating presets.
	static char buffer[ HL2SB_NET_MAX_SIZE ];
	int length = 0;
	pRead->ReadString( buffer, sizeof( buffer ), false, &length );
	lua_pushlstring( L, buffer, length );
	return 1;
}

#ifdef CLIENT_DLL
//-----------------------------------------------------------------------------
// Client side
//-----------------------------------------------------------------------------

// Buffer for the message being composed (64 kB like the reference library).
static char g_cnetBuf[ HL2SB_NET_MAX_SIZE ];
static bf_write g_cnetWrite;
static CUtlString g_cnetName;
static bool g_cnetActive = false;
static bool g_cnetReliable = true;

void HL2SB_RunLocalLuaCommand( const char *code );

namespace
{
const char kUserMessageReader[] = "bf_read";

struct UserMessageReader
{
	bf_read *buffer;
	int start;
};

UserMessageReader *CheckUserMessageReader( lua_State *state )
{
	UserMessageReader *reader = static_cast<UserMessageReader *>( luaL_checkudata( state, 1, kUserMessageReader ) );
	luaL_argcheck( state, reader->buffer != NULL, 1, "usermessage reader has expired" );
	return reader;
}

int UserMessageReset( lua_State *state )
{
	UserMessageReader *reader = CheckUserMessageReader( state );
	reader->buffer->Reset();
	reader->buffer->Seek( reader->start );
	return 0;
}

int UserMessageReadInteger( lua_State *state )
{
	const int bits = (int)lua_tointeger( state, lua_upvalueindex( 1 ) );
	lua_pushinteger( state, CheckUserMessageReader( state )->buffer->ReadSBitLong( bits ) );
	return 1;
}

int UserMessageReadFloat( lua_State *state )
{
	lua_pushnumber( state, CheckUserMessageReader( state )->buffer->ReadFloat() );
	return 1;
}

int UserMessageReadBool( lua_State *state )
{
	lua_pushboolean( state, CheckUserMessageReader( state )->buffer->ReadOneBit() != 0 );
	return 1;
}

int UserMessageReadEntity( lua_State *state )
{
	const int index = CheckUserMessageReader( state )->buffer->ReadShort();
	lua_pushentity( state, index > 0 && index < MAX_EDICTS ? C_BaseEntity::Instance( index ) : NULL );
	return 1;
}

int UserMessageReadVector( lua_State *state )
{
	Vector value;
	CheckUserMessageReader( state )->buffer->ReadBitVec3Coord( value );
	lua_pushvector( state, value );
	return 1;
}

int UserMessageReadAngle( lua_State *state )
{
	QAngle value;
	CheckUserMessageReader( state )->buffer->ReadBitAngles( value );
	lua_pushangle( state, value );
	return 1;
}

int UserMessageReadString( lua_State *state )
{
	char value[MAX_USER_MSG_DATA + 1];
	int length = 0;
	CheckUserMessageReader( state )->buffer->ReadString( value, sizeof( value ), false, &length );
	lua_pushlstring( state, value, length );
	return 1;
}

void RegisterUserMessageReader( lua_State *state )
{
	if ( luaL_newmetatable( state, kUserMessageReader ) )
	{
		static const luaL_Reg functions[] = {
			{ "Reset", UserMessageReset }, { "ReadFloat", UserMessageReadFloat },
			{ "ReadBool", UserMessageReadBool }, { "ReadEntity", UserMessageReadEntity },
			{ "ReadVector", UserMessageReadVector }, { "ReadAngle", UserMessageReadAngle },
			{ "ReadString", UserMessageReadString }, { NULL, NULL }
		};
		luaL_register( state, NULL, functions );
		static const char *const names[] = { "ReadChar", "ReadShort", "ReadLong" };
		static const int widths[] = { 8, 16, 32 };
		for ( int i = 0; i < ARRAYSIZE( names ); ++i )
		{
			lua_pushinteger( state, widths[i] );
			lua_pushcclosure( state, UserMessageReadInteger, 1 );
			lua_setfield( state, -2, names[i] );
		}
		lua_pushvalue( state, -1 );
		lua_setfield( state, -2, "__index" );
		lua_pushliteral( state, "bf_read" );
		lua_setfield( state, -2, "__type" );
	}
	lua_pop( state, 1 );
}

bool DispatchLocalLuaCommand( bf_read &message )
{
	if ( message.GetNumBitsLeft() < HL2SB_NET_HEADER_BITS + 8 )
		return false;
	bf_read payload = message;
	if ( payload.ReadUBitLong( HL2SB_NET_HEADER_BITS ) != 0 || payload.ReadByte() != kLuaCmdType )
		return false;

	// This is only for the in-process single-player link. A server with one
	// slot, a remote client and a demo must never be treated as a local host.
	if ( !g_bLuaInitialized || !engine || engine->IsPlayingDemo() || gpGlobals->maxClients != 1 )
		return true;
	const INetChannelInfo *channel = engine->GetNetChannelInfo();
	if ( !channel || !channel->IsLoopback() )
		return true;

	char code[kLuaCmdBufferSize];
	payload.SetAssertOnOverflow( false );
	if ( payload.GetNumBitsLeft() > ( kLuaCmdBufferSize - 1 ) * 8 ||
		 !payload.ReadString( code, sizeof( code ) ) || payload.GetNumBitsLeft() != 0 )
		return true;

	// Run while processing this packet. The sound mixer consumes the other
	// sounds in the same packet at PacketEnd, before the next command frame.
	HL2SB_RunLocalLuaCommand( code );
	return true;
}

bool DispatchLegacyUserMessage( lua_State *state, bf_read &message )
{
	if ( message.GetNumBitsLeft() < HL2SB_NET_HEADER_BITS )
		return false;
	bf_read payload = message;
	const char *transport = HL2SB_NetworkIDToString( (unsigned short)payload.ReadUBitLong( HL2SB_NET_HEADER_BITS ) );
	if ( !transport || Q_stricmp( transport, "hl2sb_umsg" ) != 0 )
		return false;

	// Keep the existing HL2SB transport header for older servers. The Lua
	// handler sees the same native reader interface as a legacy usermessage.
	payload.SetAssertOnOverflow( false );
	const int start = payload.GetNumBitsRead();
	char messageName[MAX_USER_MSG_DATA + 1];
	if ( !payload.ReadString( messageName, sizeof( messageName ) ) )
		return true;

	const int top = lua_gettop( state );
	lua_getglobal( state, "usermessage" );
	if ( lua_istable( state, -1 ) )
	{
		lua_getfield( state, -1, "IncomingMessage" );
		if ( lua_isfunction( state, -1 ) )
		{
			lua_pushstring( state, messageName );
			UserMessageReader *reader = static_cast<UserMessageReader *>( lua_newuserdata( state, sizeof( UserMessageReader ) ) );
			reader->buffer = &payload;
			reader->start = start;
			luaL_getmetatable( state, kUserMessageReader );
			lua_setmetatable( state, -2 );
			// Root the reader across the callback, then invalidate the borrowed buffer.
			lua_pushvalue( state, -1 );
			lua_insert( state, top + 1 );
			luasrc_pcall( state, 2, 0, 0 );
			reader->buffer = NULL;
		}
	}
	lua_settop( state, top );
	return true;
}
}

// Reference behavior: the C side never calls receivers directly; it calls Lua
// net.Incoming( length ), which reads the header and dispatches to whatever
// Lua has installed (default: net.Receivers).  length covers the 16-bit id
// plus the payload, exactly like the reference dispatcher.
static void MsgFunc_LuaNet( bf_read &msg )
{
	if ( !L )
	{
		luasrc_LuaInfoMsgF( "[net] no lua state for receive\n" );
		return;
	}

	if ( DispatchLocalLuaCommand( msg ) || DispatchLegacyUserMessage( L, msg ) )
		return;

	Net_SetRead( &msg );

	lua_getglobal( L, "net" );
	if ( lua_istable( L, -1 ) )
	{
		lua_getfield( L, -1, "Incoming" );
		if ( lua_isfunction( L, -1 ) )
		{
			lua_pushnumber( L, (lua_Number)msg.GetNumBitsLeft() );
			luasrc_pcall( L, 1, 0, 0 );
		}
		else
		{
			lua_pop( L, 1 );
		}
	}
	lua_pop( L, 1 );

	Net_SetRead( NULL );
}

static unsigned char s_LuaNetFragments[ HL2SB_NET_MAX_SIZE ];
static int s_LuaNetFragmentBytes = 0;
static int s_LuaNetFragmentBits = 0;

static void MsgFunc_LuaNetFragment( bf_read &msg )
{
	const int totalBits = msg.ReadLong();
	const int offset = msg.ReadLong();
	const int bytes = msg.GetNumBitsLeft() / 8;
	if ( totalBits < HL2SB_NET_HEADER_BITS || totalBits > HL2SB_NET_MAX_SIZE * 8 ||
		 offset < 0 || bytes <= 0 || offset + bytes > ( totalBits + 7 ) / 8 )
	{
		s_LuaNetFragmentBytes = s_LuaNetFragmentBits = 0;
		return;
	}
	if ( offset == 0 )
	{
		s_LuaNetFragmentBytes = 0;
		s_LuaNetFragmentBits = totalBits;
	}
	if ( offset != s_LuaNetFragmentBytes || totalBits != s_LuaNetFragmentBits )
	{
		s_LuaNetFragmentBytes = s_LuaNetFragmentBits = 0;
		return;
	}
	msg.ReadBits( s_LuaNetFragments + offset, bytes * 8 );
	s_LuaNetFragmentBytes += bytes;
	if ( s_LuaNetFragmentBytes == ( totalBits + 7 ) / 8 )
	{
		bf_read complete;
		complete.StartReading( s_LuaNetFragments, s_LuaNetFragmentBytes, 0, totalBits );
		s_LuaNetFragmentBytes = s_LuaNetFragmentBits = 0;
		MsgFunc_LuaNet( complete );
	}
}

static void EnsureLuaNetHook()
{
	static bool bHooked = false;
	if ( bHooked )
		return;
	usermessages->HookMessage( "LuaNet", MsgFunc_LuaNet );
	usermessages->HookMessage( "LuaNetFragment", MsgFunc_LuaNetFragment );
	bHooked = true;
}

// net.Receive( name, func ) lives in Lua (net.lua); nothing to do here.

// net.ReadBit() -> int (0/1)
static int net_ReadBit( lua_State *L )
{
	bf_read *pRead = Net_GetRead( L, 1 );
	lua_pushinteger( L, pRead ? pRead->ReadOneBit() : 0 );
	return 1;
}

// net.ReadInt( bits ) - signed N-bit read
static int net_ReadInt( lua_State *L )
{
	int bits = luaL_optint( L, 1, 32 );
	bf_read *pRead = Net_GetRead( L, bits );
	lua_pushinteger( L, pRead ? pRead->ReadSBitLong( bits ) : 0 );
	return 1;
}

// net.ReadFloat() -> number
static int net_ReadFloat( lua_State *L )
{
	bf_read *pRead = Net_GetRead( L, 32 );
	lua_pushnumber( L, pRead ? pRead->ReadFloat() : 0.0f );
	return 1;
}

// net.ReadDouble() -> number
static int net_ReadDouble( lua_State *L )
{
	bf_read *pRead = Net_GetRead( L, 64 );
	if ( !pRead ) return 0;
	double value = 0.0;
	pRead->ReadBits( &value, 64 );
	lua_pushnumber( L, value );
	return 1;
}

// net.ReadVector() -> Vector
static int net_ReadMatrix( lua_State *L )
{
    bf_read *reader = Net_GetRead( L, 512 );
    if ( !reader ) return 0;
    VMatrix matrix;
    for ( int row = 0; row < 4; ++row )
        for ( int col = 0; col < 4; ++col )
            matrix[row][col] = reader->ReadFloat();
    lua_pushvmatrix( L, matrix );
    return 1;
}

static int net_ReadVector( lua_State *L )
{
	Vector v;
	bf_read *pRead = Net_GetRead( L, 3 );
	if ( pRead )
		pRead->ReadBitVec3Coord( v );
	else
		v = vec3_origin;
	lua_pushvector( L, v );
	return 1;
}

// net.ReadAngle() -> Angle
static int net_ReadNormal( lua_State *L )
{
    bf_read *reader = Net_GetRead( L, 3 );
    if (!reader) return 0;
    Vector value = vec3_origin;
    reader->ReadBitVec3Normal(value);
    lua_pushvector(L, value);
    return 1;
}

static int net_ReadAngle( lua_State *L )
{
	QAngle a;
	bf_read *pRead = Net_GetRead( L, 3 );
	if ( pRead )
		pRead->ReadBitAngles( a );
	else
		a = vec3_angle;
	lua_pushangle( L, a );
	return 1;
}

// net.ReadEntity() -> entity
static int net_ReadEntity( lua_State *L )
{
	bf_read *pRead = Net_GetRead();
	int idx = pRead ? pRead->ReadShort() : 0;
	C_BaseEntity *pEnt = idx ? C_BaseEntity::Instance( idx ) : NULL;
	lua_pushentity( L, pEnt );
	return 1;
}

// --- HL2SB GMod compat: wiki-checked members (client realm) ---

static int net_ReadBool( lua_State *L )
{
	bf_read *pRead = Net_GetRead( L, 1 );
	lua_pushboolean( L, pRead ? pRead->ReadOneBit() != 0 : false );
	return 1;
}

static int net_ReadData( lua_State *L )
{
	int nBytes = luaL_checkint( L, 1 );

	// reference behavior: lengths above 65535 raise a Lua error
	if ( nBytes <= 0 )
	{
		lua_pushstring( L, "" );
		return 1;
	}
	if ( nBytes > 0xffff )
		return luaL_error( L, "net.ReadData: Invalid length %i!", nBytes );

	bf_read *pRead = Net_GetRead();
	if ( !pRead )
	{
		lua_pushstring( L, "" );
		return 1;
	}

	static char s_pBuf[ 0xffff ];
	pRead->ReadBytes( s_pBuf, nBytes );
	lua_pushlstring( L, s_pBuf, nBytes );
	return 1;
}

static int net_ReadColor( lua_State *L )
{
	if ( !Net_GetRead() )
	{
		lua_pushnil( L );
		return 1;
	}
	int r = Net_GetRead()->ReadByte();
	int g = Net_GetRead()->ReadByte();
	int b = Net_GetRead()->ReadByte();
	int a = Net_GetRead()->ReadByte();
	lua_pushcolor( L, Color( r, g, b, a ) );
	return 1;
}

static int net_ReadTable( lua_State *L )
{
	char szBuf[ 4096 ];
	int iLen = sizeof( szBuf ) - 1;
	if ( Net_GetRead() )
	{
		Net_GetRead()->ReadString( szBuf, iLen );
		szBuf[ iLen ] = '\0';
	}
	else
	{
		szBuf[ 0 ] = '\0';
	}
	while ( lua_gettop( L ) < 1 ) lua_pushnil( L );
	lua_pushstring( L, szBuf );
	lua_replace( L, 1 );
	return luasrc_UTIL_JSONToTable( L );
}

static int net_BytesLeft( lua_State *L )
{
	bf_read *pRead = Net_GetRead();
	lua_pushinteger( L, pRead ? pRead->GetNumBytesLeft() : 0 );
	return 1;
}

static int net_Abort( lua_State *L )
{
	g_cnetActive = false;
	return 0;
}

// net.Start( name, [unreliable=false] ) -> bool
static int net_Start( lua_State *L )
{
	const char *pszName = luaL_checkstring( L, 1 );

	unsigned short nID = HL2SB_NetStringToID( pszName );
	if ( nID == 0 )
	{
		const ConVar *devMessages = cvar->FindVar( "hl2sb_dev_msgs" );
		if ( devMessages && devMessages->GetBool() && gpGlobals )
		{
			INetworkStringTable *table = Net_NameTable();
			Msg( "[HL2SB] net pool CLIENT missing '%s' count=%d tick=%d time=%.6f last_server=%.6f\n",
				pszName, table ? table->GetNumStrings() : -1, gpGlobals->tickcount,
				gpGlobals->curtime, engine->GetLastTimeStamp() );
		}
		// reference behavior: same error text for an unpooled name
		return luaL_error( L, "Calling net.Start with unpooled message name! (Did you forget to call util.AddNetworkString serverside?)" );
	}

	if ( g_cnetActive )
	{
		luasrc_LuaWarnMsgF( "Warning! A net message (%s) is already started! Discarding in favor of the new message! (%s)\n",
			g_cnetName.Get(), pszName );
	}

	g_cnetName = pszName;
	g_cnetWrite.StartWriting( g_cnetBuf, sizeof( g_cnetBuf ) );
	g_cnetWrite.WriteByte( 0 );
	g_cnetWrite.WriteUBitLong( nID, HL2SB_NET_HEADER_BITS );
	g_cnetActive = true;

	// reference behavior: messages are reliable unless the caller marks them
	g_cnetReliable = ( lua_toboolean( L, 2 ) == 0 );

	return 1;
}

// every writer silently does nothing when no message is started (reference
// behavior: the write bindings check the started flag first)
static int net_WriteBit( lua_State *L )
{
	if ( !g_cnetActive )
		return 0;

	// GMod wiki: net.WriteBit( boolean ) - addons pass true/false here,
	// stock code passes 0/1 numbers.  luaL_checkint rejects booleans,
	// which killed the hitnumbers handlers mid-message.
	int val;
	if ( lua_type( L, 1 ) == LUA_TBOOLEAN )
		val = lua_toboolean( L, 1 ) ? 1 : 0;
	else
		val = luaL_checkint( L, 1 );
	g_cnetWrite.WriteOneBit( val ? 1 : 0 );
	return 0;
}

static int net_WriteInt( lua_State *L )
{
	if ( !g_cnetActive )
		return 0;
	int val = luaL_checkint( L, 1 );
	int bits = luaL_optint( L, 2, 32 );
	g_cnetWrite.WriteSBitLong( val, bits );
	return 0;
}

static int net_WriteUInt( lua_State *L )
{
	if ( !g_cnetActive )
		return 0;
	unsigned int val = static_cast<unsigned int>( luaL_checkinteger( L, 1 ) );
	const int bits = Net_UIntBitCount( L, 2 );
	if ( bits )
		g_cnetWrite.WriteUBitLong( val, bits );
	return 0;
}

static int net_WriteString( lua_State *L )
{
	if ( !g_cnetActive )
		return 0;
	const char *sz = luaL_checkstring( L, 1 );
	g_cnetWrite.WriteString( sz );
	return 0;
}

static int net_WriteFloat( lua_State *L )
{
	if ( !g_cnetActive )
		return 0;
	g_cnetWrite.WriteFloat( (float)luaL_checknumber( L, 1 ) );
	return 0;
}

static int net_WriteDouble( lua_State *L )
{
	if ( !g_cnetActive )
		return 0;
	const double value = luaL_checknumber( L, 1 );
	g_cnetWrite.WriteBits( &value, 64 );
	return 0;
}

static int net_WriteMatrix( lua_State *L )
{
    if ( !g_cnetActive ) return 0;
    const VMatrix &matrix = luaL_checkvmatrix( L, 1 );
    for ( int row = 0; row < 4; ++row )
        for ( int col = 0; col < 4; ++col )
            g_cnetWrite.WriteFloat( matrix[row][col] );
    return 0;
}

static int net_WriteVector( lua_State *L )
{
	if ( !g_cnetActive )
		return 0;
	Vector v = luaL_checkvector( L, 1 );
	g_cnetWrite.WriteBitVec3Coord( v );
	return 0;
}

static int net_WriteNormal( lua_State *L )
{
    if (!g_cnetActive) return 0;
    const Vector value = luaL_checkvector(L, 1);
    g_cnetWrite.WriteBitVec3Normal(value);
    return 0;
}

static int net_WriteAngle( lua_State *L )
{
	if ( !g_cnetActive )
		return 0;
	QAngle a = luaL_checkangle( L, 1 );
	g_cnetWrite.WriteBitAngles( a );
	return 0;
}

static int net_WriteEntity( lua_State *L )
{
	if ( !g_cnetActive )
		return 0;
	CBaseEntity *pEnt = luaL_checkentity( L, 1 );
	g_cnetWrite.WriteShort( pEnt ? pEnt->entindex() : 0 );
	return 0;
}

static int net_WriteBool( lua_State *L )
{
	if ( !g_cnetActive )
		return 0;
	g_cnetWrite.WriteOneBit( lua_toboolean( L, 1 ) ? 1 : 0 );
	return 0;
}

static int net_WriteData( lua_State *L )
{
	if ( !g_cnetActive )
		return 0;

	size_t nLen = 0;
	const char *pszData = luaL_checklstring( L, 1, &nLen );
	int nBytes = (int)luaL_optint( L, 2, (int)nLen );

	// reference behavior: length above 65536 is rejected with a warning
	if ( nBytes > 0x10000 )
	{
		luasrc_LuaWarnMsgF( "net.WriteData: Invalid length %i!\n", nBytes );
		return 0;
	}
	if ( nBytes <= 0 )
		return 0;
	if ( nBytes > (int)nLen )
	{
		luasrc_LuaWarnMsgF( "net.WriteData (%s): Warning! Given length (%i) is longer than length of provided data (%i)! Clamping!\n",
			g_cnetName.Get(), nBytes, (int)nLen );
		nBytes = (int)nLen;
	}

	g_cnetWrite.WriteBytes( pszData, nBytes );
	return 0;
}

static int net_WriteColor( lua_State *L )
{
	if ( !g_cnetActive )
		return 0;
	Color clr = luaL_checkcolor( L, 1 );
	bool bWriteAlpha = lua_isnone( L, 2 ) ? true : ( lua_toboolean( L, 2 ) != 0 );
	g_cnetWrite.WriteByte( clr.r() );
	g_cnetWrite.WriteByte( clr.g() );
	g_cnetWrite.WriteByte( clr.b() );
	if ( bWriteAlpha ) g_cnetWrite.WriteByte( clr.a() );
	return 0;
}

static int net_WriteTable( lua_State *L )
{
	if ( !g_cnetActive )
		return 0;
	luasrc_UTIL_TableToJSON( L );	// reads stack slot 1 (the table), pushes JSON
	const char *pszJson = lua_tostring( L, -1 );
	g_cnetWrite.WriteString( pszJson ? pszJson : "" );
	lua_pop( L, 1 );
	return 0;
}

static int net_BytesWritten( lua_State *L )
{
	lua_pushinteger( L, g_cnetActive ? g_cnetWrite.GetNumBytesWritten() : 0 );
	return 1;
}

// net.SendToServer()
//
// Reference behavior: one immediate engine call per message - no queue, no
// per-frame rate limit.  An overflowed buffer is warned about (every time)
// and the message still goes out with whatever made it into the buffer.
static int net_SendToServer( lua_State *L )
{
	if ( !g_cnetActive )
		return 0;

	g_cnetActive = false;

	if ( g_cnetWrite.IsOverflowed() )
	{
		luasrc_LuaWarnMsgF( "Trying to send an overflowed net message!\n" );
	}

	// A refused send used to be silently dropped; every property action rides
	// this path, so report it instead of leaving a dead click with no trace.
	if ( !engine->SendLuaNetMessage( g_cnetWrite.GetData(), g_cnetWrite.GetNumBitsWritten(), g_cnetReliable ) )
	{
		luasrc_LuaWarnMsgF( "net.SendToServer: engine refused message '%s' (%d bits)\n",
			g_cnetName.Get(), g_cnetWrite.GetNumBitsWritten() );
	}
	return 0;
}

static const luaL_Reg net_funcs[] = {
	{ "Start",        net_Start },
	{ "SendToServer", net_SendToServer },
	{ "WriteBit",     net_WriteBit },
	{ "WriteInt",     net_WriteInt },
	{ "WriteUInt",    net_WriteUInt },
	{ "WriteString",  net_WriteString },
	{ "WriteFloat",   net_WriteFloat },
	{ "WriteDouble",  net_WriteDouble },
	{ "WriteMatrix",  net_WriteMatrix },
	{ "WriteVector",  net_WriteVector },
	{ "WriteNormal",  net_WriteNormal },
	{ "WriteAngle",   net_WriteAngle },
	{ "WriteEntity",  net_WriteEntity },
	{ "WriteBool",    net_WriteBool },
	{ "ReadBool",     net_ReadBool },
	{ "WriteData",    net_WriteData },
	{ "ReadData",     net_ReadData },
	{ "WriteColor",   net_WriteColor },
	{ "ReadColor",    net_ReadColor },
	{ "WriteTable",   net_WriteTable },
	{ "ReadTable",    net_ReadTable },
	{ "BytesWritten", net_BytesWritten },
	{ "BytesLeft",    net_BytesLeft },
	{ "Abort",        net_Abort },
	{ "ReadHeader",   net_ReadHeader },
	{ "ReadBit",      net_ReadBit },
	{ "ReadInt",      net_ReadInt },
	{ "ReadUInt",     net_ReadUInt },
	{ "ReadString",   net_ReadString },
	{ "ReadFloat",    net_ReadFloat },
	{ "ReadDouble",   net_ReadDouble },
	{ "ReadMatrix",   net_ReadMatrix },
	{ "ReadVector",   net_ReadVector },
	{ "ReadNormal",   net_ReadNormal },
	{ "ReadAngle",    net_ReadAngle },
	{ "ReadEntity",   net_ReadEntity },
	{ NULL, NULL }
};

LUALIB_API int luaopen_net( lua_State *L )
{
	HL2SB_RegisterNetConstants( L );
	RegisterUserMessageReader( L );
	// net.Receive / net.Receivers / net.Incoming are created by the Lua
	// extension (includes/extensions/net.lua), like the reference library.
	// The client also arms the "LuaNet" usermessage hook here: nothing else
	// in C knows when Lua receivers appear, and the hook is per-dll state.
	EnsureLuaNetHook();
	luaL_register( L, "net", net_funcs );
	return 1;
}

#else // !CLIENT_DLL
//-----------------------------------------------------------------------------
// Server side
//-----------------------------------------------------------------------------

static char g_netBuf[ HL2SB_NET_MAX_SIZE ];
static bf_write g_netWrite;
static CUtlString g_netName;
static unsigned short g_netID = 0;
static bool g_netActive = false;
// GMod: net.Start( name, unreliable = false ) - messages are RELIABLE unless
// the caller explicitly marks them unreliable.  This flag mirrors that second
// argument; SendNetMessage applies it to the recipient filter.
static bool g_netUnreliable = false;

// Legacy usermessages have their own composition state, independent of net.
// The envelope remains compatible with clients using the older Lua receiver.
static char s_UserMessageBuffer[MAX_USER_MSG_DATA];
static bf_write s_UserMessageWrite;
static CRecipientFilter s_UserMessageRecipients;
static bool s_UserMessageActive = false;

static CBaseEntity *umsg_CheckEntity( lua_State *L, int index )
{
	if ( lua_isnoneornil( L, index ) )
		return NULL;
	bool entityType = false;
	if ( lua_type( L, index ) == LUA_TUSERDATA && lua_getmetatable( L, index ) )
	{
		lua_pushliteral( L, "MetaID" );
		lua_rawget( L, -2 );
		entityType = lua_tointeger( L, -1 ) == 9;
		lua_pop( L, 2 );
	}
	if ( !entityType )
		luaL_argerror( L, index, "Entity expected" );
	return lua_toentity( L, index );
}

static CBasePlayer *umsg_CheckPlayer( lua_State *L, int index )
{
	CBaseEntity *entity = umsg_CheckEntity( L, index );
	if ( !entity || !entity->IsPlayer() )
		luaL_argerror( L, index, "Player expected" );
	return static_cast<CBasePlayer *>(entity);
}

static int umsg_Start( lua_State *L )
{
	const char *name = luaL_checkstring( L, 1 );
	s_UserMessageActive = false;
	s_UserMessageRecipients.Reset();
	if ( lua_isnoneornil( L, 2 ) )
	{
		s_UserMessageRecipients.AddAllPlayers();
	}
	else if ( luaL_testudata( L, 2, "CRecipientFilter" ) || luaL_testudata( L, 2, "CPASFilter" ) )
	{
		s_UserMessageRecipients.CopyFrom( luaL_checkrecipientfilter( L, 2 ) );
	}
	else if ( lua_istable( L, 2 ) )
	{
		lua_pushnil( L );
		while ( lua_next( L, 2 ) != 0 )
		{
			s_UserMessageRecipients.AddRecipient( umsg_CheckPlayer( L, -1 ) );
			lua_pop( L, 1 );
		}
	}
	else
	{
		s_UserMessageRecipients.AddRecipient( umsg_CheckPlayer( L, 2 ) );
	}
	const unsigned short id = HL2SB_AddNetworkString( "hl2sb_umsg" );
	if ( !id )
		return luaL_error( L, "Unable to register usermessage transport" );
	s_UserMessageWrite.StartWriting( s_UserMessageBuffer, sizeof(s_UserMessageBuffer) );
	s_UserMessageWrite.SetAssertOnOverflow( false );
	s_UserMessageWrite.WriteUBitLong( id, HL2SB_NET_HEADER_BITS );
	s_UserMessageWrite.WriteString( name );
	s_UserMessageActive = true;
	return 0;
}

static int umsg_End( lua_State *L )
{
	if ( !s_UserMessageActive )
		return luaL_error( L, "umsg.End called without umsg.Start" );
	s_UserMessageActive = false;
	if ( s_UserMessageWrite.IsOverflowed() )
	{
		luasrc_LuaWarnMsgF( "Usermessage exceeded the transport limit; message discarded\n" );
		return 0;
	}
	s_UserMessageRecipients.MakeReliable();
	UserMessageBegin( s_UserMessageRecipients, "LuaNet" );
	MessageWriteBits( s_UserMessageWrite.GetData(), s_UserMessageWrite.GetNumBitsWritten() );
	MessageEnd();
	return 0;
}

static int umsg_WriteInteger( lua_State *L )
{
	const int value = (int)luaL_checknumber( L, 1 );
	if ( s_UserMessageActive )
		s_UserMessageWrite.WriteSBitLong( value, (int)lua_tointeger( L, lua_upvalueindex(1) ) );
	return 0;
}

static int umsg_WriteBool( lua_State *L )
{
	if ( s_UserMessageActive ) s_UserMessageWrite.WriteOneBit( lua_toboolean( L, 1 ) );
	return 0;
}

static int umsg_WriteFloat( lua_State *L )
{
	const float value = (float)luaL_checknumber( L, 1 );
	if ( s_UserMessageActive ) s_UserMessageWrite.WriteFloat( value );
	return 0;
}

static int umsg_WriteString( lua_State *L )
{
	const char *value = luaL_checkstring( L, 1 );
	if ( s_UserMessageActive ) s_UserMessageWrite.WriteString( value );
	return 0;
}

static int umsg_WriteEntity( lua_State *L )
{
	CBaseEntity *entity = umsg_CheckEntity( L, 1 );
	if ( s_UserMessageActive ) s_UserMessageWrite.WriteShort( entity ? entity->entindex() : 0 );
	return 0;
}

static int umsg_WriteVector( lua_State *L )
{
	const Vector value = luaL_checkvector( L, 1 );
	if ( s_UserMessageActive ) s_UserMessageWrite.WriteBitVec3Coord( value );
	return 0;
}

static int umsg_WriteAngle( lua_State *L )
{
	const QAngle value = luaL_checkangle( L, 1 );
	if ( s_UserMessageActive ) s_UserMessageWrite.WriteBitAngles( value );
	return 0;
}

void HL2SB_InstallNativeUserMessages( lua_State *L )
{
	// Add the legacy envelope before clients receive their initial string table.
	HL2SB_AddNetworkString( "hl2sb_umsg" );

	static const luaL_Reg functions[] = {
		{ "Start", umsg_Start }, { "End", umsg_End },
		{ "Bool", umsg_WriteBool }, { "Float", umsg_WriteFloat },
		{ "String", umsg_WriteString }, { "Entity", umsg_WriteEntity },
		{ "Vector", umsg_WriteVector }, { "Angle", umsg_WriteAngle },
		{ NULL, NULL }
	};
	luaL_register( L, "umsg", functions );
	const char *names[] = { "Char", "Short", "Long" };
	const int bits[] = { 8, 16, 32 };
	for ( int i = 0; i < ARRAYSIZE(names); ++i )
	{
		lua_pushinteger( L, bits[i] );
		lua_pushcclosure( L, umsg_WriteInteger, 1 );
		lua_setfield( L, -2, names[i] );
	}
	lua_pop( L, 1 );
}

// net.Start( name, [unreliable=false] ) -> bool
static int net_Start( lua_State *L )
{
	const char *pszName = luaL_checkstring( L, 1 );

	unsigned short nID = HL2SB_NetStringToID( pszName );
	if ( nID == 0 )
	{
		// reference behavior: same error text for an unpooled name
		return luaL_error( L, "Calling net.Start with unpooled message name! (Did you forget to call util.AddNetworkString serverside?)" );
	}

	if ( g_netActive )
	{
		luasrc_LuaWarnMsgF( "Warning! A net message (%s) is already started! Discarding in favor of the new message! (%s)\n",
			g_netName.Get(), pszName );
	}

	g_netName = pszName;
	g_netID = nID;
	g_netWrite.StartWriting( g_netBuf, sizeof( g_netBuf ) );
	g_netWrite.WriteUBitLong( nID, HL2SB_NET_HEADER_BITS );
	g_netActive = true;
	g_netUnreliable = ( lua_toboolean( L, 2 ) != 0 );

	return 1;
}

static int net_WriteBit( lua_State *L )
{
	if ( !g_netActive )
		return 0;

	// GMod wiki: net.WriteBit( boolean ) - addons pass true/false here,
	// stock code passes 0/1 numbers.  luaL_checkint rejects booleans,
	// which killed the hitnumbers handlers mid-message.
	int val;
	if ( lua_type( L, 1 ) == LUA_TBOOLEAN )
		val = lua_toboolean( L, 1 ) ? 1 : 0;
	else
		val = luaL_checkint( L, 1 );
	g_netWrite.WriteOneBit( val ? 1 : 0 );
	return 0;
}

static int net_WriteInt( lua_State *L )
{
	if ( !g_netActive )
		return 0;
	int val = luaL_checkint( L, 1 );
	int bits = luaL_optint( L, 2, 32 );
	g_netWrite.WriteSBitLong( val, bits );
	return 0;
}

static int net_WriteUInt( lua_State *L )
{
	if ( !g_netActive )
		return 0;
	unsigned int val = static_cast<unsigned int>( luaL_checkinteger( L, 1 ) );
	const int bits = Net_UIntBitCount( L, 2 );
	if ( bits )
		g_netWrite.WriteUBitLong( val, bits );
	return 0;
}

static int net_WriteString( lua_State *L )
{
	if ( !g_netActive )
		return 0;
	const char *sz = luaL_checkstring( L, 1 );
	g_netWrite.WriteString( sz );
	return 0;
}

static int net_WriteFloat( lua_State *L )
{
	if ( !g_netActive )
		return 0;
	g_netWrite.WriteFloat( (float)luaL_checknumber( L, 1 ) );
	return 0;
}

static int net_WriteDouble( lua_State *L )
{
	if ( !g_netActive )
		return 0;
	const double value = luaL_checknumber( L, 1 );
	g_netWrite.WriteBits( &value, 64 );
	return 0;
}

static int net_WriteMatrix( lua_State *L )
{
    if ( !g_netActive ) return 0;
    const VMatrix &matrix = luaL_checkvmatrix( L, 1 );
    for ( int row = 0; row < 4; ++row )
        for ( int col = 0; col < 4; ++col )
            g_netWrite.WriteFloat( matrix[row][col] );
    return 0;
}

static int net_WriteVector( lua_State *L )
{
	if ( !g_netActive )
		return 0;
	Vector v = luaL_checkvector( L, 1 );
	g_netWrite.WriteBitVec3Coord( v );
	return 0;
}

static int net_WriteNormal( lua_State *L )
{
    if (!g_netActive) return 0;
    const Vector value = luaL_checkvector(L, 1);
    g_netWrite.WriteBitVec3Normal(value);
    return 0;
}

static int net_WriteAngle( lua_State *L )
{
	if ( !g_netActive )
		return 0;
	QAngle a = luaL_checkangle( L, 1 );
	g_netWrite.WriteBitAngles( a );
	return 0;
}

static int net_WriteEntity( lua_State *L )
{
	if ( !g_netActive )
		return 0;
	CBaseEntity *pEnt = luaL_checkentity( L, 1 );
	g_netWrite.WriteShort( pEnt ? pEnt->entindex() : 0 );
	return 0;
}

static int net_WriteBool( lua_State *L )
{
	if ( !g_netActive )
		return 0;
	g_netWrite.WriteOneBit( lua_toboolean( L, 1 ) ? 1 : 0 );
	return 0;
}

static int net_WriteData( lua_State *L )
{
	if ( !g_netActive )
		return 0;

	size_t nLen = 0;
	const char *pszData = luaL_checklstring( L, 1, &nLen );
	int nBytes = (int)luaL_optint( L, 2, (int)nLen );

	// reference behavior: length above 65536 is rejected with a warning
	if ( nBytes > 0x10000 )
	{
		luasrc_LuaWarnMsgF( "net.WriteData: Invalid length %i!\n", nBytes );
		return 0;
	}
	if ( nBytes <= 0 )
		return 0;
	if ( nBytes > (int)nLen )
	{
		luasrc_LuaWarnMsgF( "net.WriteData (%s): Warning! Given length (%i) is longer than length of provided data (%i)! Clamping!\n",
			g_netName.Get(), nBytes, (int)nLen );
		nBytes = (int)nLen;
	}

	g_netWrite.WriteBytes( pszData, nBytes );
	return 0;
}

static int net_WriteColor( lua_State *L )
{
	if ( !g_netActive )
		return 0;
	Color clr = luaL_checkcolor( L, 1 );
	bool bWriteAlpha = lua_isnone( L, 2 ) ? true : ( lua_toboolean( L, 2 ) != 0 );
	g_netWrite.WriteByte( clr.r() );
	g_netWrite.WriteByte( clr.g() );
	g_netWrite.WriteByte( clr.b() );
	if ( bWriteAlpha ) g_netWrite.WriteByte( clr.a() );
	return 0;
}

static int net_WriteTable( lua_State *L )
{
	if ( !g_netActive )
		return 0;
	luasrc_UTIL_TableToJSON( L );	// reads stack slot 1 (the table), pushes JSON
	const char *pszJson = lua_tostring( L, -1 );
	g_netWrite.WriteString( pszJson ? pszJson : "" );
	lua_pop( L, 1 );
	return 0;
}

static int net_WritePlayer( lua_State *L )
{
	if ( !g_netActive )
		return 0;
	CBasePlayer *pPlayer = luaL_checkplayer( L, 1 );
	g_netWrite.WriteShort( pPlayer ? pPlayer->entindex() : 0 );
	return 0;
}

static int net_BytesWritten( lua_State *L )
{
	lua_pushinteger( L, g_netActive ? g_netWrite.GetNumBytesWritten() : 0 );
	return 1;
}

//-----------------------------------------------------------------------------
// Purpose: common send to a recipient filter.
//
// GMod delivers net messages to the listen-server host locally - no network
// hop, nothing to drop - so even net.Start( name, true ) (unreliable)
// messages always arrive in singleplayer.  A plain CRecipientFilter is
// unreliable, and unreliable usermessages to the listen-server host get
// dropped on this branch.  Every Lua net send is therefore forced reliable;
// real-network unreliable semantics are the one reference behavior traded
// away (documented fork deviation).
//-----------------------------------------------------------------------------
static void SendLuaPayload( CRecipientFilter &filter, const bf_write &payload )
{
	filter.MakeReliable();
	const int nBits = payload.GetNumBitsWritten();
	const int nPayloadBytes = ( nBits + 7 ) >> 3;
	const unsigned char *data = (const unsigned char *)payload.GetData();
	if ( nPayloadBytes <= MAX_USER_MSG_DATA )
	{
		UserMessageBegin( filter, "LuaNet" );
		MessageWriteBits( data, nBits );
		MessageEnd();
		return;
	}

	for ( int offset = 0; offset < nPayloadBytes; offset += 240 )
	{
		const int size = MIN( 240, nPayloadBytes - offset );
		UserMessageBegin( filter, "LuaNetFragment" );
		WRITE_LONG( nBits );
		WRITE_LONG( offset );
		MessageWriteBits( data + offset, size * 8 );
		MessageEnd();
	}
}

void HL2SB_SendLuaCommand( CBasePlayer *player, const char *code )
{
	// Keep the previous transport during sign-on and for network clients.
	// A real user command means the host has loaded its per-level Lua state.
	const INetChannelInfo *channel = engine->GetPlayerNetInfo( player->entindex() );
	if ( gpGlobals->maxClients != 1 || engine->IsDedicatedServer() ||
		 !channel || !channel->IsLoopback() || player->GetLastUserCommand()->command_number <= 0 )
	{
		engine->ClientCommand( player->edict(), "lua_run_cl %s", code );
		return;
	}

	if ( Q_strlen( code ) > kLuaCmdBufferSize - 2 )
	{
		Warning( "BroadcastLua failed to write code!\n" );
		return;
	}

	// SendLua can be called between net.Start and net.Send. Leave the
	// unfinished message and its recipient list untouched.
	uint32 buffer[( kLuaCmdBufferSize + 4 ) / 4];
	bf_write payload( buffer, sizeof( buffer ) );
	payload.WriteUBitLong( 0, HL2SB_NET_HEADER_BITS );
	payload.WriteByte( kLuaCmdType );
	payload.WriteString( code );
	CSingleUserRecipientFilter filter( player );
	SendLuaPayload( filter, payload );
}

static void SendNetMessage( CRecipientFilter &filter )
{
	if ( !g_netActive )
		return;		// reference behavior: sending without Start is ignored

	// reference behavior: an overflowed buffer is warned about every time and
	// the message still goes out (with the truncated content)
	if ( g_netWrite.IsOverflowed() )
	{
		luasrc_LuaWarnMsgF( "Trying to send an overflowed net message!\n" );
	}

	// net.Start already wrote the pooled id. Send the buffer as-is.
	SendLuaPayload( filter, g_netWrite );

	g_netActive = false;
	g_netUnreliable = false;
}

// net.Send( ply|table|filter ) - reference behavior dispatches the recipient
// argument by type and never raises for an entity that cannot receive:
//   * no message started   : ignored, no error
//   * table                : only valid players are added, everything else is
//                            skipped silently
//   * NULL / stale entity  : the message is cancelled, no error
//   * entity, not a player : DevWarning + the message is cancelled
//   * CRecipientFilter     : its recipients are used
//   * anything else        : Lua type error
static int net_Send( lua_State *L )
{
	if ( !g_netActive )
		return 0;		// reference behavior: sending without Start is ignored

	CRecipientFilter filter;

	if ( lua_istable( L, 1 ) )
	{
		int n = luaL_len( L, 1 );
		for ( int i = 1; i <= n; i++ )
		{
			lua_rawgeti( L, 1, i );
			if ( HL2SB_IsEntityUserdata( L, -1 ) )
			{
				CBaseEntity *pEntity = lua_toentity( L, -1 );
				if ( pEntity != NULL && pEntity->IsPlayer() )
					filter.AddRecipient( static_cast<CBasePlayer *>( pEntity ) );
			}
			lua_pop( L, 1 );
		}
	}
	else if ( luaL_testudata( L, 1, "CRecipientFilter" ) || luaL_testudata( L, 1, "CPASFilter" ) )
	{
		filter.CopyFrom( luaL_checkrecipientfilter( L, 1 ) );
	}
	else if ( HL2SB_IsEntityUserdata( L, 1 ) )
	{
		CBaseEntity *pEntity = lua_toentity( L, 1 );

		if ( pEntity == NULL )
		{
			// reference behavior: a dropped / removed entity cancels the
			// message instead of raising - addons hand net.Send the weapon's
			// owner right after dropping the weapon.
			g_netActive = false;
			g_netUnreliable = false;
			return 0;
		}

		if ( !pEntity->IsPlayer() )
		{
			DevWarning( "Warning! Trying to net.Send a message '%s' to a non-player!\n", g_netName.Get() );
			g_netActive = false;
			g_netUnreliable = false;
			return 0;
		}

		filter.AddRecipient( static_cast<CBasePlayer *>( pEntity ) );
	}
	else
	{
		return luaL_typerror( L, 1, "Entity" );
	}

	SendNetMessage( filter );
	return 0;
}

static int SendNetMessageAtPosition( lua_State *L, bool audible )
{
	if ( !g_netActive )
		return 0;

	int slot = 1;
	while ( slot <= gpGlobals->maxClients && !UTIL_PlayerByIndex( slot ) )
		++slot;
	if ( slot > gpGlobals->maxClients )
	{
		DevWarning( "Warning! Trying to net.%s a message '%s' with no players on server!\n",
			audible ? "SendPAS" : "SendPVS", g_netName.Get() );
		g_netActive = false;
		g_netUnreliable = false;
		return 0;
	}

	const Vector origin = luaL_checkvector( L, 1 );
	CRecipientFilter filter;
	if ( audible )
		filter.AddRecipientsByPAS( origin );
	else
		filter.AddRecipientsByPVS( origin );
	SendNetMessage( filter );
	return 0;
}

static int net_SendPAS( lua_State *L ) { return SendNetMessageAtPosition( L, true ); }
static int net_SendPVS( lua_State *L ) { return SendNetMessageAtPosition( L, false ); }

// net.Broadcast()
static int net_Broadcast( lua_State *L )
{
	CBroadcastRecipientFilter filter;
	SendNetMessage( filter );
	return 0;
}

// net.SendOmit( ply|entity|table ) - GMod: send to everyone EXCEPT the given
// recipient(s).  One filter, one send: g_netActive is consumed by
// SendNetMessage, so a Lua-side loop over net.Send would drop every message
// after the first.  Non-player entities are accepted and simply ignored when
// omitting (addons pass NPCs/props here - hitnumbers omits the damage target
// unconditionally).
static int net_SendOmit( lua_State *L )
{
	CRecipientFilter filter;

	for ( int i = 1; i <= gpGlobals->maxClients; i++ )
	{
		CBasePlayer *pPlayer = UTIL_PlayerByIndex( i );
		if ( pPlayer )
			filter.AddRecipient( pPlayer );
	}

	bool bIsTable = lua_istable( L, 1 ) != 0;
	int nCount = bIsTable ? (int)luaL_len( L, 1 ) : 1;

	for ( int i = 1; i <= nCount; i++ )
	{
		if ( bIsTable )
			lua_rawgeti( L, 1, i );

		if ( !lua_isnil( L, -1 ) )
		{
			CBaseEntity *pEnt = luaL_checkentity( L, -1 );
			if ( pEnt && pEnt->IsPlayer() )
				filter.RemoveRecipient( static_cast<CBasePlayer *>( pEnt ) );
		}

		if ( bIsTable )
			lua_pop( L, 1 );
	}

	SendNetMessage( filter );
	return 0;
}

//-----------------------------------------------------------------------------
// Server side of the client -> server transport.
//
// The engine hands each incoming clc_LuaNetMessage here (via
// IServerGameClients::ProcessLuaNetMessage).  Reference behavior: resolve
// nothing in C - just expose the payload through bf_read and call Lua's
// net.Incoming( length, player ); the default Lua implementation reads the
// 16-bit header and dispatches to net.Receivers.
//-----------------------------------------------------------------------------
void HL2SB_LuaNetMessageReceived( edict_t *pEdict, bf_read &msg )
{
	if ( !L || msg.IsOverflowed() )
		return;

	int nBits = msg.GetNumBitsLeft();

	CBasePlayer *pPlayer = NULL;
	int iEntIndex = pEdict ? ENTINDEX( pEdict ) : 0;
	if ( iEntIndex >= 1 && iEntIndex <= gpGlobals->maxClients )
		pPlayer = UTIL_PlayerByIndex( iEntIndex );

	Net_SetRead( &msg );

	lua_getglobal( L, "net" );
	if ( lua_istable( L, -1 ) )
	{
		lua_getfield( L, -1, "Incoming" );
		if ( lua_isfunction( L, -1 ) )
		{
			lua_pushnumber( L, (lua_Number)nBits );
			if ( pPlayer )
				lua_pushplayer( L, pPlayer );
			else
				lua_pushnil( L );
			luasrc_pcall( L, 2, 0, 0 );
		}
		else
		{
			lua_pop( L, 1 );
			// A dropped dispatch used to be silent; report it once so a dead
			// client->server action leaves a trace instead of nothing.
			static bool s_bReportedNoIncoming = false;
			if ( !s_bReportedNoIncoming )
			{
				s_bReportedNoIncoming = true;
				luasrc_LuaWarnMsgF( "LuaNetMessage: net.Incoming is not a function -- every Lua net message from clients is being dropped\n" );
			}
		}
	}
	lua_pop( L, 1 );

	Net_SetRead( NULL );
}

// net.Receive( name, func ) lives in Lua (net.lua); nothing to do here.

// net.ReadBit() -> int (0/1)
static int net_ReadBit( lua_State *L )
{
	bf_read *pRead = Net_GetRead( L, 1 );
	lua_pushinteger( L, pRead ? pRead->ReadOneBit() : 0 );
	return 1;
}

static int net_ReadInt( lua_State *L )
{
	int bits = luaL_optint( L, 1, 32 );
	bf_read *pRead = Net_GetRead( L, bits );
	lua_pushinteger( L, pRead ? pRead->ReadSBitLong( bits ) : 0 );
	return 1;
}

static int net_ReadFloat( lua_State *L )
{
	bf_read *pRead = Net_GetRead( L, 32 );
	lua_pushnumber( L, pRead ? pRead->ReadFloat() : 0.0f );
	return 1;
}

static int net_ReadDouble( lua_State *L )
{
	bf_read *pRead = Net_GetRead( L, 64 );
	if ( !pRead ) return 0;
	double value = 0.0;
	pRead->ReadBits( &value, 64 );
	lua_pushnumber( L, value );
	return 1;
}

static int net_ReadMatrix( lua_State *L )
{
    bf_read *reader = Net_GetRead( L, 512 );
    if ( !reader ) return 0;
    VMatrix matrix;
    for ( int row = 0; row < 4; ++row )
        for ( int col = 0; col < 4; ++col )
            matrix[row][col] = reader->ReadFloat();
    lua_pushvmatrix( L, matrix );
    return 1;
}

static int net_ReadVector( lua_State *L )
{
	Vector v = vec3_origin;
	bf_read *pRead = Net_GetRead( L, 3 );
	if ( pRead )
		pRead->ReadBitVec3Coord( v );
	lua_pushvector( L, v );
	return 1;
}

static int net_ReadNormal( lua_State *L )
{
    bf_read *reader = Net_GetRead( L, 3 );
    if (!reader) return 0;
    Vector value = vec3_origin;
    reader->ReadBitVec3Normal(value);
    lua_pushvector(L, value);
    return 1;
}

static int net_ReadAngle( lua_State *L )
{
	QAngle a = vec3_angle;
	bf_read *pRead = Net_GetRead( L, 3 );
	if ( pRead )
		pRead->ReadBitAngles( a );
	lua_pushangle( L, a );
	return 1;
}

static int net_ReadEntity( lua_State *L )
{
	bf_read *pRead = Net_GetRead();
	int idx = pRead ? pRead->ReadShort() : 0;
	CBaseEntity *pEnt = idx ? UTIL_EntityByIndex( idx ) : NULL;
	lua_pushentity( L, pEnt );
	return 1;
}

// --- HL2SB GMod compat: wiki-checked members ---

static int net_ReadBool( lua_State *L )
{
	bf_read *pRead = Net_GetRead( L, 1 );
	lua_pushboolean( L, pRead ? pRead->ReadOneBit() != 0 : false );
	return 1;
}

// net.ReadData( length )
static int net_ReadData( lua_State *L )
{
	int nBytes = luaL_checkint( L, 1 );

	// reference behavior: lengths above 65535 raise a Lua error
	if ( nBytes <= 0 )
	{
		lua_pushstring( L, "" );
		return 1;
	}
	if ( nBytes > 0xffff )
		return luaL_error( L, "net.ReadData: Invalid length %i!", nBytes );

	bf_read *pRead = Net_GetRead();
	if ( !pRead )
	{
		lua_pushstring( L, "" );
		return 1;
	}

	static char s_pBuf[ 0xffff ];
	pRead->ReadBytes( s_pBuf, nBytes );
	lua_pushlstring( L, s_pBuf, nBytes );
	return 1;
}

static int net_ReadColor( lua_State *L )
{
	if ( !Net_GetRead() )
	{
		lua_pushnil( L );
		return 1;
	}
	int r = Net_GetRead()->ReadByte();
	int g = Net_GetRead()->ReadByte();
	int b = Net_GetRead()->ReadByte();
	int a = Net_GetRead()->ReadByte();
	lua_pushcolor( L, Color( r, g, b, a ) );
	return 1;
}

static int net_ReadTable( lua_State *L )
{
	char szBuf[ 4096 ];
	int iLen = sizeof( szBuf ) - 1;
	if ( Net_GetRead() )
	{
		Net_GetRead()->ReadString( szBuf, iLen );
		szBuf[ iLen ] = '\0';
	}
	else
	{
		szBuf[ 0 ] = '\0';
	}
	// reuse util.JSONToTable's decoder: it reads the JSON string from slot 1
	while ( lua_gettop( L ) < 1 ) lua_pushnil( L );
	lua_pushstring( L, szBuf );
	lua_replace( L, 1 );
	return luasrc_UTIL_JSONToTable( L );
}

static int net_ReadPlayer( lua_State *L )
{
	bf_read *pRead = Net_GetRead();
	int idx = pRead ? pRead->ReadShort() : 0;
	CBasePlayer *pPlayer = idx ? UTIL_PlayerByIndex( idx ) : NULL;
	if ( pPlayer )
		lua_pushplayer( L, pPlayer );
	else
		lua_pushnil( L );
	return 1;
}

static int net_BytesLeft( lua_State *L )
{
	bf_read *pRead = Net_GetRead();
	lua_pushinteger( L, pRead ? pRead->GetNumBytesLeft() : 0 );
	return 1;
}

// net.Abort() - discard the in-progress message
static int net_Abort( lua_State *L )
{
	g_netActive = false;
	g_netUnreliable = false;
	return 0;
}

static const luaL_Reg net_funcs[] = {
	{ "Start",        net_Start },
	{ "WriteBit",     net_WriteBit },
	{ "WriteInt",     net_WriteInt },
	{ "WriteUInt",    net_WriteUInt },
	{ "WriteString",  net_WriteString },
	{ "WriteFloat",   net_WriteFloat },
	{ "WriteDouble",  net_WriteDouble },
	{ "WriteMatrix",  net_WriteMatrix },
	{ "WriteVector",  net_WriteVector },
	{ "WriteNormal",  net_WriteNormal },
	{ "WriteAngle",   net_WriteAngle },
	{ "WriteEntity",  net_WriteEntity },
	{ "WriteBool",    net_WriteBool },
	{ "ReadBool",     net_ReadBool },
	{ "WriteData",    net_WriteData },
	{ "ReadData",     net_ReadData },
	{ "WriteColor",   net_WriteColor },
	{ "ReadColor",    net_ReadColor },
	{ "WriteTable",   net_WriteTable },
	{ "ReadTable",    net_ReadTable },
	{ "WritePlayer",  net_WritePlayer },
	{ "ReadPlayer",   net_ReadPlayer },
	{ "BytesWritten", net_BytesWritten },
	{ "BytesLeft",    net_BytesLeft },
	{ "Abort",        net_Abort },
	{ "Send",         net_Send },
	{ "Broadcast",    net_Broadcast },
	{ "SendOmit",     net_SendOmit },
	{ "SendPAS",      net_SendPAS },
	{ "SendPVS",      net_SendPVS },
	{ "ReadHeader",   net_ReadHeader },
	{ "ReadBit",      net_ReadBit },
	{ "ReadInt",      net_ReadInt },
	{ "ReadUInt",     net_ReadUInt },
	{ "ReadString",   net_ReadString },
	{ "ReadFloat",    net_ReadFloat },
	{ "ReadDouble",   net_ReadDouble },
	{ "ReadMatrix",   net_ReadMatrix },
	{ "ReadVector",   net_ReadVector },
	{ "ReadNormal",   net_ReadNormal },
	{ "ReadAngle",    net_ReadAngle },
	{ "ReadEntity",   net_ReadEntity },
	{ NULL, NULL }
};

LUALIB_API int luaopen_net( lua_State *L )
{
	HL2SB_RegisterNetConstants( L );
	// net.Receive / net.Receivers / net.Incoming are created by the Lua
	// extension (includes/extensions/net.lua), like the reference library.
	luaL_register( L, "net", net_funcs );
	return 1;
}

#endif // CLIENT_DLL

//-----------------------------------------------------------------------------
// Drop the in-flight read and unfinished writes on a Lua state reset.
//
// The dispatch window around luasrc_shutdown()/luasrc_init() simply has no
// readers: nothing is dispatched until the new level's scripts hook in again
// (see the history in luamanager.cpp for why transitional dispatches must not
// touch a half-torn-down state).
//-----------------------------------------------------------------------------
LUA_API void luasrc_net_reset( void )
{
	Net_SetRead( NULL );
#ifdef CLIENT_DLL
	g_cnetActive = false;
	s_LuaNetFragmentBytes = s_LuaNetFragmentBits = 0;
#else
	g_netActive = false;
	g_netUnreliable = false;
	s_UserMessageActive = false;
	s_UserMessageRecipients.Reset();
#endif
}
