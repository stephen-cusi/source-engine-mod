#include "cbase.h"
#include "luamanager.h"

#include "tier0/memdbgon.h"

namespace
{
void PushFunction( lua_State *state, const char *library, const char *name )
{
	lua_getglobal( state, library );
	lua_getfield( state, -1, name );
	lua_remove( state, -2 );
}

int ToggleRecording( lua_State *state )
{
	const bool video = lua_toboolean( state, lua_upvalueindex( 1 ) ) != 0;
	const bool recording = lua_toboolean( state, lua_upvalueindex( 2 ) ) != 0;

	lua_getglobal( state, "RunConsoleCommand" );
	lua_pushstring( state, video ? ( recording ? "endmovie" : "startmovie" ) : ( recording ? "stop" : "record" ) );
	if ( !recording )
		lua_pushstring( state, video ? "gmod_video 30" : "gmod_demo" );
	lua_call( state, recording ? 1 : 2, 0 );

	lua_pushboolean( state, !recording );
	lua_replace( state, lua_upvalueindex( 2 ) );
	const char *message = video
		? ( recording ? "[HL2SB] Video recording stopped." : "[HL2SB] Video recording started (startmovie gmod_video 30)." )
		: ( recording ? "[HL2SB] Demo recording stopped." : "[HL2SB] Demo recording started (record gmod_demo)." );
	lua_getglobal( state, "print" );
	lua_pushstring( state, message );
	lua_call( state, 1, 0 );
	return 0;
}

void RegisterRecordingCommand( lua_State *state, const char *name, const char *help, bool video )
{
	PushFunction( state, "concommand", "Add" );
	lua_pushstring( state, name );
	lua_pushboolean( state, video );
	lua_pushboolean( state, false );
	lua_pushcclosure( state, ToggleRecording, 2 );
	lua_pushnil( state );
	lua_pushstring( state, help );
	lua_createtable( state, 1, 0 );
	lua_pushinteger( state, FCVAR_DONTRECORD );
	lua_rawseti( state, -2, 1 );
	lua_call( state, 5, 0 );
}

int InitializeClientServices( lua_State *state )
{
	RegisterRecordingCommand( state, "gmod_record_demo", "Toggle demo recording", false );
	RegisterRecordingCommand( state, "gmod_record_video", "Toggle video recording", true );

	return 0;
}
}

void HL2SB_InitClientLuaServices( lua_State *state )
{
	lua_pushcfunction( state, InitializeClientServices );
	luasrc_pcall( state, 0, 0, 0 );
}
