#include "cbase.h"
#include "luamanager.h"
#include "tier1/utlstring.h"
#include "tier1/utlvector.h"

#include "tier0/memdbgon.h"

namespace
{
const char *const kErrorHook = "HL2SBLuaErrorNotify";

struct ErrorToast
{
	CUtlString addon;
	CUtlString text;
	double last;
	int y;
	int width;
};

CUtlVector<ErrorToast> s_ErrorToasts;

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

int OnLuaErrorToast( lua_State *state )
{
	const char *addon = lua_type( state, 4 ) == LUA_TSTRING ? lua_tostring( state, 4 ) : NULL;
	const double now = Plat_FloatTime();
	FOR_EACH_VEC( s_ErrorToasts, i )
	{
		if ( Q_strcmp( s_ErrorToasts[i].addon.String(), addon ? addon : "" ) == 0 )
		{
			s_ErrorToasts[i].last = now;
			return 0;
		}
	}

	PushFunction( state, "language", addon ? "FormatPhrase" : "GetPhrase" );
	lua_pushstring( state, addon ? "errors.addon" : "errors.something" );
	if ( addon )
		lua_pushstring( state, addon );
	lua_call( state, addon ? 2 : 1, 1 );
	const char *text = luaL_checkstring( state, -1 );
	ErrorToast toast;
	toast.addon = addon ? addon : "";
	toast.text = text;
	toast.last = now;
	toast.y = -1;
	toast.width = 0;
	s_ErrorToasts.AddToTail( toast );
	return 0;
}

void SurfaceColor( lua_State *state, const char *method, const Color &color )
{
	PushFunction( state, "surface", method );
	lua_pushinteger( state, color.r() );
	lua_pushinteger( state, color.g() );
	lua_pushinteger( state, color.b() );
	lua_pushinteger( state, color.a() );
	lua_call( state, 4, 0 );
}

void DrawToastBox( lua_State *state, int x, int y, int width, const Color &color )
{
	PushFunction( state, "draw", "RoundedBox" );
	lua_pushinteger( state, 2 );
	lua_pushinteger( state, x );
	lua_pushinteger( state, y );
	lua_pushinteger( state, width );
	lua_pushinteger( state, 30 );
	lua_createtable( state, 0, 4 );
	lua_pushinteger( state, color.r() ); lua_setfield( state, -2, "r" );
	lua_pushinteger( state, color.g() ); lua_setfield( state, -2, "g" );
	lua_pushinteger( state, color.b() ); lua_setfield( state, -2, "b" );
	lua_pushinteger( state, color.a() ); lua_setfield( state, -2, "a" );
	lua_call( state, 6, 0 );
}

int CompareToasts( const ErrorToast *a, const ErrorToast *b )
{
	return a->last < b->last ? -1 : a->last > b->last ? 1 : 0;
}

int DrawLuaErrorToasts( lua_State *state )
{
	static ConVarRef drawHud( "cl_drawhud" );
	if ( s_ErrorToasts.Count() == 0 || ( drawHud.IsValid() && !drawHud.GetBool() ) )
		return 0;

	const double now = Plat_FloatTime();
	s_ErrorToasts.Sort( CompareToasts );
	PushFunction( state, "surface", "SetFont" );
	lua_pushstring( state, kErrorHook );
	lua_call( state, 1, 0 );

	int rowY = 32;
	for ( int i = 0; i < s_ErrorToasts.Count(); )
	{
		// Keep the text on the Lua stack because a drawing helper can append
		// another error and reallocate the vector.
		lua_pushstring( state, s_ErrorToasts[i].text.String() );
		const int textIndex = lua_gettop( state );
		int width = s_ErrorToasts[i].width;
		const int x = 32;
		const int y = s_ErrorToasts[i].y < 0 ? rowY : s_ErrorToasts[i].y;
		const double age = now - s_ErrorToasts[i].last;
		if ( width == 0 )
		{
			PushFunction( state, "surface", "GetTextSize" );
			lua_pushvalue( state, textIndex );
			lua_call( state, 1, 1 );
			width = (int)lua_tointeger( state, -1 ) + 48;
			lua_pop( state, 1 );
		}
		DrawToastBox( state, x + 2, y + 2, width, Color( 40, 40, 40, 255 ) );
		DrawToastBox( state, x, y, width, Color( 240, 240, 240, 255 ) );
		if ( age < 0.5 )
			DrawToastBox( state, x, y, width, Color( 255, 200, 0, (int)( ( 0.5 - age ) * 510.0 ) ) );

		SurfaceColor( state, "SetTextColor", Color( 90, 90, 90, 255 ) );
		PushFunction( state, "surface", "SetTextPos" );
		lua_pushinteger( state, x + 34 );
		lua_pushinteger( state, y + 6 );
		lua_call( state, 2, 0 );
		PushFunction( state, "surface", "DrawText" );
		lua_pushvalue( state, textIndex );
		lua_call( state, 1, 0 );

		SurfaceColor( state, "SetDrawColor", Color( 255, 255, 255, (int)( 150 + sin( y + now * 30 ) * 100 ) ) );
		PushFunction( state, "surface", "SetMaterial" );
		lua_pushvalue( state, lua_upvalueindex( 1 ) );
		lua_call( state, 1, 0 );
		PushFunction( state, "surface", "DrawTexturedRect" );
		lua_pushinteger( state, x + 6 );
		lua_pushinteger( state, y + 6 );
		lua_pushinteger( state, 16 );
		lua_pushinteger( state, 16 );
		lua_call( state, 4, 0 );
		lua_pop( state, 1 );

		s_ErrorToasts[i].width = width;
		s_ErrorToasts[i].y = rowY;
		rowY += 40;
		if ( now - s_ErrorToasts[i].last > 10 )
			s_ErrorToasts.Remove( i );
		else
			++i;
	}
	return 0;
}

int InitializeClientServices( lua_State *state )
{
	RegisterRecordingCommand( state, "gmod_record_demo", "Toggle demo recording", false );
	RegisterRecordingCommand( state, "gmod_record_video", "Toggle video recording", true );

	PushFunction( state, "surface", "CreateFont" );
	lua_pushstring( state, kErrorHook );
	lua_createtable( state, 0, 4 );
	lua_pushliteral( state, "Microsoft YaHei" ); lua_setfield( state, -2, "font" );
	lua_pushinteger( state, 16 ); lua_setfield( state, -2, "size" );
	lua_pushinteger( state, 800 ); lua_setfield( state, -2, "weight" );
	lua_pushboolean( state, true ); lua_setfield( state, -2, "extended" );
	lua_call( state, 2, 0 );

	PushFunction( state, "hook", "Add" );
	lua_pushliteral( state, "OnLuaError" );
	lua_pushstring( state, kErrorHook );
	lua_pushcfunction( state, OnLuaErrorToast );
	lua_call( state, 3, 0 );

	PushFunction( state, "hook", "Add" );
	lua_pushliteral( state, "HUDPaint" );
	lua_pushstring( state, kErrorHook );
	lua_getglobal( state, "Material" );
	lua_pushliteral( state, "icon16/error.png" );
	lua_call( state, 1, 1 );
	lua_pushcclosure( state, DrawLuaErrorToasts, 1 );
	lua_call( state, 3, 0 );
	return 0;
}
}

void HL2SB_InitClientLuaServices( lua_State *state )
{
	s_ErrorToasts.RemoveAll();
	lua_pushcfunction( state, InitializeClientServices );
	luasrc_pcall( state, 0, 0, 0 );
}
