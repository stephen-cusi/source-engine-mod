//=============================================================================//
//
// Purpose: The GameEvents library, ported from Experiment: Source
//          (src/public/lgameevents.cpp).
//
//          gameevent.Listen( name ) makes the engine call the Lua hook of the same
//          name whenever that game event fires, with the event's data as a table --
//          which is what GMod's gameevent.Listen does.
//
//          Both GameEvents and gameevent refer to the same library.
//
//=============================================================================//

#include "cbase.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "lgameevents.h"
#include "lbaseentity_shared.h"
#include "igameevents.h"
#include "lColor.h"
#include "tier1/LKeyValues.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

class CLuaGameEventListener : public IGameEventListener2
{
    lua_State *L;
    bool m_bForwardBreakPropEvent;

    bool ListenForEvent( const char *name )
    {
#ifdef CLIENT_DLL
        const bool bServerSide = false;
#else
        const bool bServerSide = true;
#endif
        return gameeventmanager && gameeventmanager->AddListener( this, name, bServerSide );
    }

public:
    CLuaGameEventListener( lua_State *state )
        : L( state ), m_bForwardBreakPropEvent( false )
    {
    }

    void RegisterBuiltInEvents()
    {
        ListenForEvent( "break_prop" );
    }

    void AddListener( const char *name )
    {
        if ( ListenForEvent( name ) && Q_strcmp( name, "break_prop" ) == 0 )
            m_bForwardBreakPropEvent = true;
    }

    virtual void FireGameEvent( IGameEvent *event )
    {
        const char *eventName = event->GetName();

        if ( Q_strcmp( eventName, "break_prop" ) == 0 )
        {
            const int userID = event->GetInt( "userid" );
            const int entityIndex = event->GetInt( "entindex" );
            CBaseEntity *pBreaker = userID > 0 ? UTIL_PlayerByUserId( userID ) : NULL;
            CBaseEntity *pProp = entityIndex > 0 && entityIndex < MAX_EDICTS
                ? CBaseEntity::Instance( entityIndex ) : NULL;

            LUA_CALL_HOOK_FOR_STATE_BEGIN( L, "PropBreak" );
            lua_pushentity( L, pBreaker );
            lua_pushentity( L, pProp );
            LUA_CALL_HOOK_FOR_STATE_END( L, 2, 0 );

            // The typed hook is always available. The generic event is opt-in.
            if ( !m_bForwardBreakPropEvent )
                return;
        }

        LUA_CALL_HOOK_FOR_STATE_BEGIN( L, eventName );
        lua_pushkeyvalues_as_table( L, event->m_pDataKeys );
        LUA_CALL_HOOK_FOR_STATE_END( L, 1, 0 );
    }
};

static CLuaGameEventListener *luaGameEventListener;

void InitializeLuaGameEventHandler( lua_State *L )
{
    luaGameEventListener = new CLuaGameEventListener( L );
    luaGameEventListener->RegisterBuiltInEvents();
}

void ShutdownLuaGameEventHandler( lua_State *L )
{
    if ( luaGameEventListener == NULL )
        return;

    if ( gameeventmanager )
        gameeventmanager->RemoveListener( luaGameEventListener );
    delete luaGameEventListener;
    luaGameEventListener = NULL;
}

LUA_REGISTRATION_INIT( GameEvents )

LUA_BINDING_BEGIN( GameEvents, Listen, "library", "Call a hook for this game event name, when the event occurs." )
{
    const char *name = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "eventName" );
    if ( luaGameEventListener )
        luaGameEventListener->AddListener( name );
    return 0;
}
LUA_BINDING_END()

/*
** Open GameEvents library
*/
LUALIB_API int luaopen_GameEvents( lua_State *L )
{
    LUA_REGISTRATION_COMMIT_LIBRARY( GameEvents );

    // GMod spells this `gameevent` (gameevent.Listen); publish both spellings onto
    // the table luaL_register just left on the stack.
    lua_pushvalue( L, -1 );
    lua_setglobal( L, "gameevent" );

    return 1;
}
