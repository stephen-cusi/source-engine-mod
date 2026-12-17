#include "cbase.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "lbaseentity_shared.h"
#include "basescripted.h"
#include "mathlib/lvector.h"
#ifdef CLIENT_DLL
#include "physpropclientside.h"
extern C_PhysPropClientside *HL2SB_CreateClientPhysicsProp( const char *modelName );
#else
#include "lua/luanextbot.h"
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

LUA_REGISTRATION_INIT( Entities );

#ifdef CLIENT_DLL
LUA_BINDING_BEGIN( Entities, CreateClientside, "library", "Creates an unspawned clientside scripted anim entity.", "client" )
{
    const char *name = luaL_checkstring( L, 1 );
    const int top = lua_gettop( L );
    lua_getglobal( L, "scripted_ents" );
    bool isAnim = false;
    if ( lua_istable( L, -1 ) && luasrc_PushScriptField( L, -1, "GetType" ) )
    {
        lua_pushvalue( L, 1 );
        if ( luasrc_pcall( L, 1, 1, 0 ) == 0 && lua_isstring( L, -1 ) )
            isAnim = !Q_stricmp( lua_tostring( L, -1 ), "anim" );
    }
    lua_settop( L, top );

    CBaseScripted *entity = NULL;
    if ( isAnim )
    {
        entity = new CBaseScripted;
        entity->SetClassname( name );
        if ( entity->InitializeAsClientEntity( NULL, RENDER_GROUP_OPAQUE_ENTITY ) )
        {
            entity->InitScriptedEntity( false );
            entity->m_bLuaRenderGroupRead = false;
            entity->UpdateVisibility();
        }
        else
        {
            entity->Release();
            entity = NULL;
        }
    }
    CBaseEntity::PushLuaInstanceSafe( L, entity );
    return 1;
}
LUA_BINDING_END( "Entity", "The clientside entity or NULL." )

LUA_BINDING_BEGIN( Entities, CreateClientProp, "library", "Creates a clientside physics prop.", "client" )
{
    const char *model = luaL_optstring( L, 1, "models/error.mdl" );
    if ( !model[0] ) model = "models/error.mdl";
    C_PhysPropClientside *prop = HL2SB_CreateClientPhysicsProp( model );
    if ( !prop ) return 0;
    lua_pushentity( L, prop );
    return 1;
}
LUA_BINDING_END( "Entity", "The created clientside prop." )
#endif

#define MAX_ENTITYARRAY 1024

// HL2SB GMod compat: GMod's find* functions accept a trailing-asterisk
// wildcard ("minecraft_block*", "mcblock*"); stock class-name matching broke
// every addon that relies on it (the minecraft SWEP cleans up with
// ents.FindByName("mcblock*") / ents.FindByClass("minecraft_block*")).
static bool HL2SB_EntityNameMatch( const char *pszName, const char *pszPattern )
{
	int nPattern = Q_strlen( pszPattern );
	if ( nPattern > 0 && pszPattern[ nPattern - 1 ] == '*' )
		return !Q_strncmp( pszName, pszPattern, nPattern - 1 );
	return !Q_strcmp( pszName, pszPattern );
}

static bool HL2SB_ClassPatternMatch( const char *name, const char *pattern )
{
    const char *star = NULL;
    const char *retry = NULL;
    while ( *name )
    {
        if ( *pattern == '*' )
        {
            star = ++pattern;
            retry = name;
        }
        else if ( *pattern == '?' || ( *pattern && Q_strnicmp( pattern, name, 1 ) == 0 ) )
        {
            ++pattern;
            ++name;
        }
        else if ( star )
        {
            pattern = star;
            name = ++retry;
        }
        else
            return false;
    }
    while ( *pattern == '*' )
        ++pattern;
    return *pattern == '\0';
}

LUA_BINDING_BEGIN( Entities, Find, "library", "Finds the entity by its entity index" )
{
    int iEntity = LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "entityIndex" );
    CBaseEntity *ent = CBaseEntity::Instance( iEntity );

    if ( !ent )
    {
        CBaseEntity::PushLuaInstanceSafe( L, NULL );
        return 1;
    }

    CBaseEntity::PushLuaInstanceSafe( L, ent );
    return 1;
}
LUA_BINDING_END( "Entity", "The found entity or NULL entity" )

#ifndef CLIENT_DLL
bool OPGM_RegisterRuntimeNextBot( lua_State *L, const char *pszClassName )
{
    if ( EntityFactoryDictionary()->FindFactory( pszClassName ) )
        return false;

    const int nTop = lua_gettop( L );
    lua_getglobal( L, "scripted_ents" );
    bool bNextBot = false;
    if ( lua_istable( L, -1 ) && luasrc_PushScriptField( L, -1, "Get" ) )
    {
        lua_pushstring( L, pszClassName );
        if ( luasrc_pcall( L, 1, 1, 0 ) == 0 && lua_istable( L, -1 ) )
        {
            // Get returns a copy with the base's inherited fields merged in.
            lua_pushliteral( L, "Type" );
            lua_rawget( L, -2 );
            bNextBot = lua_type( L, -1 ) == LUA_TSTRING && !Q_stricmp( lua_tostring( L, -1 ), "nextbot" );
        }
    }
    lua_settop( L, nTop );

    if ( bNextBot )
        RegisterLuaNextBot( pszClassName );
    return bNextBot;
}

LUA_BINDING_BEGIN( Entities, CreateByName, "library", "Creates an entity by the given class name", "server" )
{
    const char *pszClassName = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "className" );

    LUA_EXPECTED_SCRIPTED_LIBRARY_BEGIN( LUA_SCRIPTEDENTITIESLIBNAME );
    OPGM_RegisterRuntimeNextBot( L, pszClassName );
    CBaseEntity *pEntity = CreateEntityByName( pszClassName );
    LUA_EXPECTED_SCRIPTED_LIBRARY_END( LUA_SCRIPTEDENTITIESLIBNAME );

    // HL2SB: make "the addon got something it cannot script" diagnosable.  A
    // NULL here (no factory registered for the classname) and a non-scripted
    // fallback both used to surface only as "attempt to call a nil value
    // (method ...)" back in the addon.
    if ( pEntity == NULL )
    {
        luasrc_LuaErrorMsgF( "[HL2SB] ents.Create('%s'): no entity factory registered\n", pszClassName );
    }

    CBaseScripted *pScripted = dynamic_cast< CBaseScripted * >( pEntity );
    if ( pScripted != NULL )
    {
        // HL2SB GMod compat: bind the Lua class table at CREATE time, not at
        // Spawn.  GMod's ents.Create returns an entity that already answers its
        // ENT methods; here the binding happened in CBaseScripted::Spawn, so any
        // addon that configures the entity between ents.Create and :Spawn()
        // (the minecraft SWEP's SpawnMinecraftBlock: SetPlayer / SetBlockID /
        // SetRotation before ent:Spawn()) hit "attempt to call a nil value
        // (method ...)".  InitScriptedEntity() is idempotent (guards on
        // m_nTableReference < 0), so the later Spawn is a no-op re-entry.
        // bCallInitialize=false: ENT:Initialize must run at :Spawn(), after the
        // script has set a model (GMod semantics) -- running it here made
        // minecraft_block's PhysicsInit fail with no model set yet.
        pScripted->InitScriptedEntity( false );

        // GMod ents.Create returns an unspawned entity.  Initialize and the
        // engine spawn lifecycle run only after the script calls ent:Spawn().
        // Dispatching here changes the order for every SENT and breaks code
        // that sets the model, parent or network values between Create and
        // Spawn.
    }
    else if ( pEntity != NULL )
    {
        // HL2SB (2026-09-21): a plain ENGINE entity is a perfectly legal
        // ents.Create target -- GMod's wiki documents exactly this and the
        // caller still gets a working, unspawned entity (it calls :Spawn()
        // itself).  npc_bullseye (scp049's hate target), prop_physics and
        // env_shake (Nuke Pack blasts) all come through here, and each one
        // printed this Warning once per spawn.  The only interesting failure
        // is pEntity == NULL above, which already has its own diagnostic.
    }

    CBaseEntity::PushLuaInstanceSafe( L, pEntity );
    return 1;
}
LUA_BINDING_END( "Entity", "The created entity" )
#endif

LUA_BINDING_BEGIN( Entities, CreatePredictedEntityByName, "class", "Create predicted entity by name." )
{
    const char *pszClassName = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "className" );
    const char *pszModule = LUA_BINDING_ARGUMENT( luaL_checkstring, 2, "module" );
    int nLine = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "line" );
    bool bPersists = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optboolean, 4, false, "shouldPersist" );

    CBaseEntity::PushLuaInstanceSafe( L, CBaseEntity::CreatePredictedEntityByName( pszClassName, pszModule, nLine, bPersists ) );
    return 1;
}
LUA_BINDING_END( "Entity", "The predicted entity." )

LUA_BINDING_BEGIN( Entities, GetAlongRay, "library", "Finds all entities along the given ray." )
{
    CBaseEntity *pList[MAX_ENTITYARRAY];

    Vector start = LUA_BINDING_ARGUMENT( luaL_checkvector, 1, "start" );
    Vector end = LUA_BINDING_ARGUMENT( luaL_checkvector, 2, "end" );
    Vector mins = LUA_BINDING_ARGUMENT( luaL_checkvector, 3, "mins" );
    Vector maxs = LUA_BINDING_ARGUMENT( luaL_checkvector, 4, "maxs" );

    Ray_t ray;
    ray.Init( start, end, mins, maxs );

    int count = UTIL_EntitiesAlongRay( pList, MAX_ENTITYARRAY, ray, UINT_MAX );

    lua_newtable( L );

    for ( int i = 0; i < count; i++ )
    {
        lua_pushinteger( L, i );
        CBaseEntity::PushLuaInstanceSafe( L, pList[i] );
        lua_settable( L, -3 );
    }

    lua_pushinteger( L, count );
    return 2;
}
LUA_BINDING_END( "table", "A table of entities found.", "integer", "The number of entities found." )

LUA_BINDING_BEGIN( Entities, GetInBox, "library", "Finds all entities in the given box. Note that clientPartitionMask is only available on the client." )
{
    CBaseEntity *pList[MAX_ENTITYARRAY];

    Vector mins = LUA_BINDING_ARGUMENT( luaL_checkvector, 1, "mins" );
    Vector maxs = LUA_BINDING_ARGUMENT( luaL_checkvector, 2, "maxs" );
    int flagMask = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optinteger, 3, PARTITION_CLIENT_NON_STATIC_EDICTS, "flagMask" );

#ifdef CLIENT_DLL
    int partitionMask = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optinteger, 4, PARTITION_CLIENT_NON_STATIC_EDICTS, "clientPartitionMask" );
    int count = UTIL_EntitiesInBox( pList, MAX_ENTITYARRAY, mins, maxs, flagMask, partitionMask );
#else
    int count = UTIL_EntitiesInBox( pList, MAX_ENTITYARRAY, mins, maxs, flagMask );
#endif

    lua_newtable( L );

    for ( int i = 0; i < count; i++ )
    {
        lua_pushinteger( L, i );
        CBaseEntity::PushLuaInstanceSafe( L, pList[i] );
        lua_settable( L, -3 );
    }

    lua_pushinteger( L, count );
    return 2;
}
LUA_BINDING_END( "table", "A table of entities found.", "integer", "The number of entities found." )

LUA_BINDING_BEGIN( Entities, GetInSphere, "library", "Finds all entities in the given sphere. Note that clientPartitionMask is only available on the client." )
{
    CBaseEntity *pList[MAX_ENTITYARRAY];

    Vector position = LUA_BINDING_ARGUMENT( luaL_checkvector, 1, "position" );
    float radius = LUA_BINDING_ARGUMENT( luaL_checknumber, 2, "radius" );

    // HL2SB: 0 means "no flag filter" -- the server reads a non-zero mask as a
    // requirement (util.cpp:317) and this defaulted to
    // PARTITION_CLIENT_NON_STATIC_EDICTS = 1<<7 = FL_ATCONTROLS, so on the server
    // every call came back empty.  See the note on FindInSphere below.
    int flagMask = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optinteger, 3, 0, "flagMask" );

#ifdef CLIENT_DLL
    int partitionMask = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optinteger, 4, PARTITION_CLIENT_NON_STATIC_EDICTS, "partitionMask" );
    int count = UTIL_EntitiesInSphere( pList, MAX_ENTITYARRAY, position, radius, flagMask, partitionMask );
#else
    int count = UTIL_EntitiesInSphere( pList, MAX_ENTITYARRAY, position, radius, flagMask );
#endif

    lua_newtable( L );

    for ( int i = 0; i < count; i++ )
    {
        lua_pushinteger( L, i );
        CBaseEntity::PushLuaInstanceSafe( L, pList[i] );
        lua_settable( L, -3 );
    }

    lua_pushinteger( L, count );
    return 2;
}
LUA_BINDING_END( "table", "A table of entities found.", "integer", "The number of entities found." )

#ifdef GAME_DLL

LUA_BINDING_BEGIN( Entities, FindInPVS, "library", "Finds the entities in the PVS of a Vector or Entity.", "server" )
{
    const Vector *pViewPoint = static_cast<const Vector *>( luaL_testudata( L, 1, "Vector" ) );
    Vector viewOrigin;
    if ( pViewPoint )
    {
        viewOrigin = *pViewPoint;
    }
    else
    {
        CBaseEntity *pViewEntity = luaL_checkentity( L, 1 );
        CBasePlayer *pPlayer = ToBasePlayer( pViewEntity );
        if ( pPlayer && pPlayer->GetViewEntity() )
            pViewEntity = pPlayer->GetViewEntity();
        viewOrigin = pViewEntity->EyePosition();
    }

    unsigned char pvs[MAX_MAP_CLUSTERS / 8];
    engine->GetPVSForCluster( engine->GetClusterForOrigin( viewOrigin ), sizeof( pvs ), pvs );

    lua_newtable( L );
    int index = 0;
    for ( CBaseEntity *pEntity = gEntList.NextEnt( NULL ); pEntity; pEntity = gEntList.NextEnt( pEntity ) )
    {
        if ( !pEntity->edict() )
            continue;

        Vector mins, maxs;
        pEntity->GetRootMoveParent()->CollisionProp()->WorldSpaceSurroundingBounds( &mins, &maxs );
        if ( !engine->CheckBoxInPVS( mins, maxs, pvs, sizeof( pvs ) ) )
            continue;

        CBaseEntity::PushLuaInstanceSafe( L, pEntity );
        lua_rawseti( L, -2, ++index );
    }

    return 1;
}
LUA_BINDING_END( "table", "A sequential table of entities found." )

LUA_BINDING_BEGIN( Entities, GetInPvs, "library", "Goes through the entities and find the ones that are in the PVS of the provided vector.", "server" )
{
    Vector vecViewOrigin = LUA_BINDING_ARGUMENT( luaL_checkvector, 1, "viewOrigin" );

    static byte pvs[MAX_MAP_CLUSTERS / 8];
    int clusterIndex = engine->GetClusterForOrigin( vecViewOrigin );

    if ( clusterIndex < 0 )
    {
        lua_newtable( L );
        lua_pushinteger( L, 0 );
        return 2;
    }

    engine->GetPVSForCluster( clusterIndex, sizeof( pvs ), pvs );

    int count = 0;

    lua_newtable( L );

    for ( CBaseEntity *pEntity = gEntList.NextEnt( NULL ); pEntity; pEntity = gEntList.NextEnt( pEntity ) )
    {
        // Only return attached ents.
        if ( !pEntity->edict() )
            continue;

        CBaseEntity *pParent = pEntity->GetRootMoveParent();

        Vector vecSurroundMins, vecSurroundMaxs;
        pParent->CollisionProp()->WorldSpaceSurroundingBounds( &vecSurroundMins, &vecSurroundMaxs );
        if ( !engine->CheckBoxInPVS( vecSurroundMins, vecSurroundMaxs, pvs, sizeof( pvs ) ) )
            continue;

        lua_pushinteger( L, count );
        CBaseEntity::PushLuaInstanceSafe( L, pEntity );
        lua_settable( L, -3 );
        count++;

        if ( count >= MAX_ENTITYARRAY )
        {
            DevWarning( "UTIL_EntitiesInPVS: Reached max (%d) entities in PVS (skipping the rest)\n", MAX_ENTITYARRAY );
            break;
        }
    }

    lua_pushinteger( L, count );

    return 2;
}
LUA_BINDING_END( "table", "A table of entities found.", "integer", "The number of entities found." )

// LUA_BINDING_BEGIN( Entities, AddPostClientMessageEntity, "library", "Adds an entity to the post client message list.", "server" )
//{
//     CBaseEntity *entity = LUA_BINDING_ARGUMENT( luaL_checkentity, 1, "entity" );
//
//     gEntList.AddPostClientMessageEntity( entity );
//     return 0;
// }
// LUA_BINDING_END()

LUA_BINDING_BEGIN( Entities, CleanDeleteList, "library", "Cleans up the delete list.", "server" )
{
    gEntList.CleanupDeleteList();
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Entities, Clear, "library", "Clears the entity list.", "server" )
{
    gEntList.Clear();
    return 0;
}
LUA_BINDING_END()

// HL2SB (2026-09-24): the GAME_DLL guard pauses here, because the
// FindAllByClass / FindByClass pair below is SHARED -- its body carries its
// own #ifdef CLIENT_DLL branch (ClientEntityList vs gEntList) -- and must
// compile on BOTH realms.  While it sat inside the GAME_DLL block the
// client build compiled it away entirely: server.dll registered
// ents.FindByClass, client.dll did not, and every GMod addon's finder call
// on the client died "attempt to call a nil value (field 'FindByClass')"
// (caught by a binary string scan 2026-09-24: FindByClass server=1 hit,
// client=0).  Server output is unchanged by the split -- GAME_DLL reopens
// right after the shared pair's registration.
#endif // GAME_DLL

// ents.FindByClass returns matching entities and accepts wildcard patterns.
LUA_BINDING_BEGIN( Entities, FindAllByClass, "library", "Finds all entities whose class name matches (trailing * = prefix wildcard)" )
{
    const char *pszPattern = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "className" );

    lua_newtable( L );

    CBaseEntity *pEnt = NULL;
    int i = 0;
#ifdef CLIENT_DLL
    while ( ( pEnt = ClientEntityList().NextBaseEntity( pEnt ) ) != NULL )
#else
    while ( ( pEnt = gEntList.NextEnt( pEnt ) ) != NULL )
#endif
    {
        if ( HL2SB_ClassPatternMatch( pEnt->GetClassname(), pszPattern ) )
        {
            lua_pushinteger( L, ++i );
            CBaseEntity::PushLuaInstanceSafe( L, pEnt );
            lua_settable( L, -3 );
        }
    }

    return 1;
}
LUA_BINDING_END( "table", "A table of every entity whose class name matches." )

// HL2SB (2026-09-22): GMod spells this ents.FindByClass.  The binding above
// existed under the Team Sandbox name only, so ents.FindByClass was nil on
// BOTH realms -- effects.Register()'s hot-reload branch
// (lua/includes/modules/effects.lua:38) calls it on the client every time an
// effect script is re-run, and every GMod addon that scans by class calls it
// everywhere.  Same function, GMod's name.  (A thin wrapper, because
// LUA_REGISTER_METHOD mints a RegHelper struct from the function name and the
// FindAllByClass one already exists.)
static int Entities_FindByClass( lua_State *L )
{
    return Entities_FindAllByClass( L );
}
LUA_REGISTER_METHOD( Entities_luaRegistry, "FindByClass", Entities_FindByClass )

// GAME_DLL resumes: everything below (nearest/within/by-model finders) is
// server-side gEntList work, tagged "server" in its binding docs.
#ifdef GAME_DLL

LUA_BINDING_BEGIN( Entities, FindByClassNearest, "library", "Finds the nearest entity by its class name", "server" )
{
    const char *className = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "className" );
    Vector position = LUA_BINDING_ARGUMENT( luaL_checkvector, 2, "position" );
    float maxDistance = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "maxDistance" );

    CBaseEntity::PushLuaInstanceSafe( L, gEntList.FindEntityByClassnameNearest( className, position, maxDistance ) );
    return 1;
}
LUA_BINDING_END( "Entity", "The entity found, or NULL if not found." )

LUA_BINDING_BEGIN( Entities, FindByClassWithin, "library", "Finds an entity by its class name within a radius", "server" )
{
    const char *className = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "className" );
    Vector position = LUA_BINDING_ARGUMENT( luaL_checkvector, 2, "position" );
    float maxDistance = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "maxDistance" );
    CBaseEntity *startEntity = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optentity, 4, NULL, "startEntity" );

    CBaseEntity::PushLuaInstanceSafe( L, gEntList.FindEntityByClassnameWithin( startEntity, className, position, maxDistance ) );
    return 1;
}
LUA_BINDING_END( "Entity", "The entity found, or NULL if not found." )

LUA_BINDING_BEGIN( Entities, FindByModel, "library", "Finds an entity by its model name", "server" )
{
    const char *modelName = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "modelName" );
    CBaseEntity *startEntity = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optentity, 2, NULL, "startEntity" );

    CBaseEntity::PushLuaInstanceSafe( L, gEntList.FindEntityByModel( startEntity, modelName ) );
    return 1;
}
LUA_BINDING_END( "Entity", "The entity found, or NULL if not found." )

// HL2SB GMod compat: ents.FindByName( pattern ) answers a TABLE of every
// entity whose targetname matches and accepts GMod's trailing-asterisk
// wildcard ("mcblock*" -- the minecraft addon tags every block with it).
// Server-only: the client entity list carries no targetnames.
LUA_BINDING_BEGIN( Entities, FindByName, "library", "Finds all entities whose name matches (trailing * = prefix wildcard)", "server" )
{
    const char *pszPattern = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "name" );

    lua_newtable( L );

    CBaseEntity *pEnt = NULL;
    int i = 0;
    while ( ( pEnt = gEntList.NextEnt( pEnt ) ) != NULL )
    {
        if ( HL2SB_EntityNameMatch( STRING( pEnt->GetEntityName() ), pszPattern ) )
        {
            lua_pushinteger( L, ++i );
            CBaseEntity::PushLuaInstanceSafe( L, pEnt );
            lua_settable( L, -3 );
        }
    }

    return 1;
}
LUA_BINDING_END( "table", "A table of every entity whose name matches." )

LUA_BINDING_BEGIN( Entities, FindByNameNearest, "library", "Finds the nearest entity by its name", "server" )
{
    const char *name = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "name" );
    Vector position = LUA_BINDING_ARGUMENT( luaL_checkvector, 2, "position" );
    float maxDistance = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "maxDistance" );

    CBaseEntity::PushLuaInstanceSafe( L, gEntList.FindEntityByNameNearest( name, position, maxDistance ) );
    return 1;
}
LUA_BINDING_END( "Entity", "The entity found, or NULL if not found." )

LUA_BINDING_BEGIN( Entities, FindByNameWithin, "library", "Finds an entity by its name within a radius", "server" )
{
    const char *name = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "name" );
    Vector position = LUA_BINDING_ARGUMENT( luaL_checkvector, 2, "position" );
    float maxDistance = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "maxDistance" );
    CBaseEntity *startEntity = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optentity, 4, NULL, "startEntity" );

    CBaseEntity::PushLuaInstanceSafe( L, gEntList.FindEntityByNameWithin( startEntity, name, position, maxDistance ) );
    return 1;
}
LUA_BINDING_END( "Entity", "The entity found, or NULL if not found." )

LUA_BINDING_BEGIN( Entities, FindByTarget, "library", "Finds an entity by its target name", "server" )
{
    const char *target = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "target" );
    CBaseEntity *startEntity = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optentity, 2, NULL, "startEntity" );

    CBaseEntity::PushLuaInstanceSafe( L, gEntList.FindEntityByTarget( startEntity, target ) );
    return 1;
}
LUA_BINDING_END( "Entity", "The entity found, or NULL if not found." )

LUA_BINDING_BEGIN( Entities, FindClassNearestFacing, "library", "Finds the nearest entity of a class facing a direction", "server" )
{
    Vector position = LUA_BINDING_ARGUMENT( luaL_checkvector, 1, "position" );
    Vector direction = LUA_BINDING_ARGUMENT( luaL_checkvector, 2, "direction" );
    float maxDistance = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "maxDistance" );
    const char *className = LUA_BINDING_ARGUMENT( luaL_checkstring, 4, "className" );

    CBaseEntity::PushLuaInstanceSafe( L, gEntList.FindEntityClassNearestFacing( position, direction, maxDistance, strdup( className ) ) );
    return 1;
}
LUA_BINDING_END( "Entity", "The entity found, or NULL if not found." )

LUA_BINDING_BEGIN( Entities, FindGeneric, "library", "Finds an entity by its generic name", "server" )
{
    const char *generic = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "generic" );
    CBaseEntity *startEntity = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optentity, 2, NULL, "startEntity" );

    CBaseEntity::PushLuaInstanceSafe( L, gEntList.FindEntityGeneric( startEntity, generic ) );
    return 1;
}
LUA_BINDING_END( "Entity", "The entity found, or NULL if not found." )

LUA_BINDING_BEGIN( Entities, FindGenericNearest, "library", "Finds the nearest entity by its generic name", "server" )
{
    const char *generic = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "generic" );
    Vector position = LUA_BINDING_ARGUMENT( luaL_checkvector, 2, "position" );
    float maxDistance = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "maxDistance" );

    CBaseEntity::PushLuaInstanceSafe( L, gEntList.FindEntityGenericNearest( generic, position, maxDistance ) );
    return 1;
}
LUA_BINDING_END( "Entity", "The entity found, or NULL if not found." )

LUA_BINDING_BEGIN( Entities, FindGenericWithin, "library", "Finds an entity by its generic name within a radius", "server" )
{
    const char *generic = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "generic" );
    Vector position = LUA_BINDING_ARGUMENT( luaL_checkvector, 2, "position" );
    float maxDistance = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "maxDistance" );
    CBaseEntity *startEntity = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optentity, 4, NULL, "startEntity" );

    CBaseEntity::PushLuaInstanceSafe( L, gEntList.FindEntityGenericWithin( startEntity, generic, position, maxDistance ) );
    return 1;
}
LUA_BINDING_END( "Entity", "The entity found, or NULL if not found." )

LUA_BINDING_BEGIN( Entities, FindNearestFacing, "library", "Finds the nearest entity facing a direction", "server" )
{
    Vector position = LUA_BINDING_ARGUMENT( luaL_checkvector, 1, "position" );
    Vector direction = LUA_BINDING_ARGUMENT( luaL_checkvector, 2, "direction" );
    float maxDistance = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "maxDistance" );

    CBaseEntity::PushLuaInstanceSafe( L, gEntList.FindEntityNearestFacing( position, direction, maxDistance ) );
    return 1;
}
LUA_BINDING_END( "Entity", "The entity found, or NULL if not found." )

LUA_BINDING_BEGIN( Entities, FindProcedural, "library", "Finds an entity by its procedural name", "server" )
{
    const char *procedural = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "procedural" );
    CBaseEntity *startEntity = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optentity, 2, NULL, "startEntity" );

    CBaseEntity::PushLuaInstanceSafe( L, gEntList.FindEntityProcedural( procedural, startEntity ) );
    return 1;
}
LUA_BINDING_END( "Entity", "The entity found, or NULL if not found." )

LUA_BINDING_BEGIN( Entities, IsClearing, "library", "Checks if the entity list is being cleared", "server" )
{
    lua_pushboolean( L, gEntList.IsClearingEntities() );
    return 1;
}
LUA_BINDING_END( "boolean", "True if the entity list is being cleared, false otherwise." )

LUA_BINDING_BEGIN( Entities, NotifyCreate, "library", "Notifies the entity list that an entity was created", "server" )
{
    CBaseEntity *entity = LUA_BINDING_ARGUMENT( luaL_checkentity, 1, "entity" );

    gEntList.NotifyCreateEntity( entity );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Entities, NotifySpawn, "library", "Notifies the entity list that an entity was spawned", "server" )
{
    CBaseEntity *entity = LUA_BINDING_ARGUMENT( luaL_checkentity, 1, "entity" );

    gEntList.NotifySpawn( entity );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Entities, GetEdictCount, "library", "Gets the number of edicts", "server" )
{
    lua_pushinteger( L, gEntList.NumberOfEdicts() );
    return 1;
}
LUA_BINDING_END( "integer", "The number of edicts." )

LUA_BINDING_BEGIN( Entities, ReportFlagsChanged, "library", "Reports that an entity's flags have changed", "server" )
{
    CBaseEntity *entity = LUA_BINDING_ARGUMENT( luaL_checkentity, 1, "entity" );
    unsigned int flagsOld = LUA_BINDING_ARGUMENT( luaL_checknumber, 2, "flagsOld" );
    unsigned int flagsNow = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "flagsNow" );

    gEntList.ReportEntityFlagsChanged( entity, flagsOld, flagsNow );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Entities, ResetDeleteList, "library", "Resets the delete list", "server" )
{
    lua_pushinteger( L, gEntList.ResetDeleteList() );
    return 1;
}
LUA_BINDING_END( "integer", "The number of entities in the delete list." )

LUA_BINDING_BEGIN( Entities, CanCreateEntityClass, "library", "Checks if an entity class can be created", "server" )
{
    lua_pushboolean( L, CanCreateEntityClass( LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "className" ) ) );
    return 1;
}
LUA_BINDING_END( "boolean", "True if the entity class can be created, false otherwise." )

LUA_BINDING_BEGIN( Entities, FindByEdictNumber, "library", "Gets an entity by its edict number", "server" )
{
    CBaseEntity *pEntity = CBaseEntity::Instance( INDEXENT( LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "edictNumber" ) ) );
    CBaseEntity::PushLuaInstanceSafe( L, pEntity );
    return 1;
}
LUA_BINDING_END( "Entity", "The entity found, or NULL if not found." )

LUA_BINDING_BEGIN( Entities, FNullEnt, "library", "Checks if an entity is NULL", "server" )
{
    lua_pushboolean( L, FNullEnt( LUA_BINDING_ARGUMENT( luaL_checkentity, 1, "entity" )->edict() ) );
    return 1;
}
LUA_BINDING_END( "boolean", "True if the entity is NULL, false otherwise." )

LUA_BINDING_BEGIN( Entities, FindByIndex, "library", "Gets an entity by its index. Might be the same as FindByEdictNumber?", "server" )
{
    CBaseEntity::PushLuaInstanceSafe( L, UTIL_EntityByIndex( LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "index" ) ) );
    return 1;
}
LUA_BINDING_END( "Entity", "The entity found, or NULL if not found." )

LUA_BINDING_BEGIN( Entities, GetClientPvsIsExpanded, "library", "Checks if the client PVS is expanded", "server" )
{
    lua_pushboolean( L, UTIL_ClientPVSIsExpanded() );
    return 1;
}
LUA_BINDING_END( "boolean", "True if the client PVS is expanded, false otherwise." )

LUA_BINDING_BEGIN( Entities, FindClientInPvs, "library", "Finds a client in the PVS", "server" )
{
    CBaseEntity::PushLuaInstanceSafe( L,
                                    UTIL_FindClientInPVS(
                                        LUA_BINDING_ARGUMENT( luaL_checkvector, 1, "minimumVector" ),
                                        LUA_BINDING_ARGUMENT( luaL_checkvector, 2, "maximumVector" ) ) );
    return 1;
}
LUA_BINDING_END( "Entity", "The entity found, or NULL if not found." )

LUA_BINDING_BEGIN( Entities, Remove, "library", "Removes an entity", "server" )
{
    UTIL_Remove( LUA_BINDING_ARGUMENT( luaL_checkentity, 1, "entity" ) );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Entities, DisableRemoveImmediate, "library", "Disables immediate removal of entities", "server" )
{
    UTIL_DisableRemoveImmediate();
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Entities, EnableRemoveImmediate, "library", "Enables immediate removal of entities", "server" )
{
    UTIL_EnableRemoveImmediate();
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Entities, RemoveImmediate, "library", "Removes an entity immediately", "server" )
{
    UTIL_RemoveImmediate( LUA_BINDING_ARGUMENT( luaL_checkentity, 1, "entity" ) );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Entities, IsValidEdict, "library", "Checks if an entity is valid by checking if it's edict is valid and not free", "server" )
{
    lua_pushboolean( L, UTIL_IsValidEntity( LUA_BINDING_ARGUMENT( luaL_checkentity, 1, "entity" ) ) );
    return 1;
}
LUA_BINDING_END( "boolean", "True if the entity is valid, false otherwise." )

#endif  // GAME_DLL

// HL2SB: GMod's ents.FindInSphere() answers a TABLE of every entity in the
// sphere; this fork's version answered the single one gEntList happened to find
// first.  That is not a difference a script can survive:
//
//     for k, v in pairs( ents.FindInSphere( self:GetPos(), 100 ) ) do
//
// SCP-096's FindEnemy() opens with exactly that line (init.lua:201-202) and the
// userdata it got instead raised
//
//     init.lua:202: bad argument #1 to 'for iterator' (table expected, got CBaseAnimating)
//
// on the behaviour coroutine's FIRST frame -- which base_nextbot's BehaveUpdate
// answers by dropping the thread, so the bot never ran a line of its AI again and
// stood still with a clean log.  The GMod-compatible table implementation already
// existed right above as Entities.GetInSphere() (and sh_init.lua:139 aliased one
// to the other, but that file is not loaded); it is used here now.
//
// 2026-09-18: moved OUT of the GAME_DLL block below and given a client branch.
// GMod's ents.FindInSphere is SHARED, and SWEP:Reload runs on both realms --
// cod_c4's pickup (weapons/seal6-c4/shared.lua:317) raised "attempt to call a
// nil value (field 'FindInSphere')" on the client because the binding did not
// exist there at all.
LUA_BINDING_BEGIN( Entities, FindInSphere, "library", "Finds all entities within a radius" )
{
    Vector position = LUA_BINDING_ARGUMENT( luaL_checkvector, 1, "position" );
    float radius = LUA_BINDING_ARGUMENT( luaL_checknumber, 2, "radius" );

#ifdef GAME_DLL
    lua_newtable( L );
    CBaseEntity *pEntity = NULL;
    int index = 0;
    while ( ( pEntity = gEntList.FindEntityInSphere( pEntity, position, radius ) ) != NULL )
    {
        CBaseEntity::PushLuaInstanceSafe( L, pEntity );
        lua_rawseti( L, -2, ++index );
    }
    return 1;
#else
    CBaseEntity *pList[MAX_ENTITYARRAY];

    // HL2SB: the flag mask must default to 0 ("do not filter").  The server's
    // UTIL_EntitiesInSphere() reads a non-zero mask as a requirement --
    //     util.cpp:317  if ( m_flagMask && !( pEntity->GetFlags() & m_flagMask ) ) continue;
    // -- and every engine caller passes 0.  This used to default to
    // PARTITION_CLIENT_NON_STATIC_EDICTS, which is (1 << 7) = FL_ATCONTROLS on the
    // server: the table came back EMPTY for every query, and SCP-096's attack
    // loop, SeeMe, SeeMe2, its prop/door scans and playernear() all iterate it --
    // an empty table is silent, which is how "it never looks at me" and "it never
    // hits me" survived every other fix.
    int flagMask = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optinteger, 3, 0, "flagMask" );

    int partitionMask = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optinteger, 4, PARTITION_CLIENT_NON_STATIC_EDICTS, "partitionMask" );
    int count = UTIL_EntitiesInSphere( pList, MAX_ENTITYARRAY, position, radius, flagMask, partitionMask );

    lua_newtable( L );

    for ( int i = 0; i < count; i++ )
    {
        lua_pushinteger( L, i + 1 );
        CBaseEntity::PushLuaInstanceSafe( L, pList[i] );
        lua_settable( L, -3 );
    }

    return 1;
#endif
}
LUA_BINDING_END( "table", "A table of every entity found." )

LUA_BINDING_BEGIN( Entities, FirstInList, "library", "Gets the first entity in the list" )
{
#ifdef CLIENT_DLL
    CBaseEntity::PushLuaInstanceSafe( L, ClientEntityList().FirstBaseEntity() );
#else
    CBaseEntity::PushLuaInstanceSafe( L, gEntList.FirstEnt() );
#endif

    return 1;
}
LUA_BINDING_END( "Entity", "The first entity in the entity list." )

LUA_BINDING_BEGIN( Entities, GetAll, "library", "Gets all entities in the list" )
{
    lua_newtable( L );

    CBaseEntity *pEnt = NULL;
    int i = 0;
#ifdef CLIENT_DLL
    while ( ( pEnt = ClientEntityList().NextBaseEntity( pEnt ) ) != NULL )
#else
    while ( ( pEnt = gEntList.NextEnt( pEnt ) ) != NULL )
#endif
    {
        lua_pushinteger( L, ++i );  // 1-based index for Lua
        CBaseEntity::PushLuaInstanceSafe( L, pEnt );
        lua_settable( L, -3 );
    }

    return 1;
}
LUA_BINDING_END( "table", "A table of all entities in the entity list." )

LUA_BINDING_BEGIN( Entities, GetByClass, "library", "Gets all entities in the list by their class name" )
{
    const char *className = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "className" );

    lua_newtable( L );

    CBaseEntity *pEnt = NULL;
    int i = 0;
#ifdef CLIENT_DLL
    while ( ( pEnt = ClientEntityList().NextBaseEntity( pEnt ) ) != NULL )
#else
    while ( ( pEnt = gEntList.NextEnt( pEnt ) ) != NULL )
#endif
    {
        if ( !Q_strcmp( pEnt->GetClassname(), className ) )
        {
            lua_pushinteger( L, ++i );  // 1-based index for Lua
            CBaseEntity::PushLuaInstanceSafe( L, pEnt );
            lua_settable( L, -3 );
        }
    }

    return 1;
}
LUA_BINDING_END( "table", "A table of all entities in the entity list with the given class name." )

LUA_BINDING_BEGIN( Entities, FindInBox, "library", "Finds all entities whose bounding box intersects the given box" )
{
	Vector mins = LUA_BINDING_ARGUMENT( luaL_checkvector, 1, "mins" );
	Vector maxs = LUA_BINDING_ARGUMENT( luaL_checkvector, 2, "maxs" );
	for ( int axis = 0; axis < 3; ++axis )
		if ( mins[axis] > maxs[axis] ) { float temp = mins[axis]; mins[axis] = maxs[axis]; maxs[axis] = temp; }

	lua_newtable( L );

	// GMod answers a real box query: every entity whose bounding box
	// intersects the region, not merely whose origin happens to fall inside
	// it.  The origin-only walk missed entities parked exactly on the box's
	// border -- the minecraft addon's vertical neighbour check looks one block
	// size above and below, which is exactly that case, so stacked blocks
	// passed the overlap test and could be placed inside each other.
	int i = 0;
	CBaseEntity *pList[8192];
	int count = UTIL_EntitiesInBox( pList, ARRAYSIZE( pList ), mins, maxs, 0 );
	for ( int k = 0; k < count; ++k )
	{
		if ( pList[ k ] == NULL )
			continue;
		lua_pushinteger( L, ++i );
		CBaseEntity::PushLuaInstanceSafe( L, pList[ k ] );
		lua_settable( L, -3 );
	}

	return 1;
}
LUA_BINDING_END( "table", "A table of every entity whose bounding box intersects the box." )

LUA_BINDING_BEGIN( Entities, FindInCone, "library", "Finds entities in a cone" )
{
	const Vector origin = LUA_BINDING_ARGUMENT( luaL_checkvector, 1, "origin" );
	const Vector direction = LUA_BINDING_ARGUMENT( luaL_checkvector, 2, "direction" );
	const float distance = (float)luaL_checknumber( L, 3 );
	const float cosine = (float)luaL_checknumber( L, 4 );
	const Vector extent( distance + 1.0f, distance + 1.0f, distance + 1.0f );
	CBaseEntity *pList[8192];
	int count = UTIL_EntitiesInBox( pList, ARRAYSIZE( pList ), origin - extent, origin + extent, 0 );
	lua_newtable( L );
	int index = 0;
	for ( int k = 0; k < count; ++k )
	{
		CBaseEntity *entity = pList[k];
		if ( !entity ) continue;
		Vector offset = entity->WorldSpaceCenter() - origin;
		VectorNormalize( offset );
		if ( DotProduct( direction, offset ) <= cosine ) continue;
		lua_pushinteger( L, ++index );
		CBaseEntity::PushLuaInstanceSafe( L, entity );
		lua_settable( L, -3 );
	}
	return 1;
}
LUA_BINDING_END( "table", "Entities whose centers are inside the cone." )

LUA_BINDING_BEGIN( Entities, NextInList, "library", "Gets the next entity in the list" )
{
    CBaseEntity *pCurrent = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optentity, 1, NULL, "startingEntity" );

#ifdef CLIENT_DLL
    CBaseEntity::PushLuaInstanceSafe( L, ClientEntityList().NextBaseEntity( pCurrent ) );
#else
    CBaseEntity::PushLuaInstanceSafe( L, gEntList.NextEnt( pCurrent ) );
#endif

    return 1;
}
LUA_BINDING_END( "Entity", "The next entity in the entity list." )

LUA_BINDING_BEGIN( Entities, GetCount, "library", "Gets the number of entities in the list" )
{
#ifdef CLIENT_DLL
    lua_pushinteger( L, ClientEntityList().NumberOfEntities() );
#else
    lua_pushinteger( L, gEntList.NumberOfEntities() );
#endif

    return 1;
}
LUA_BINDING_END( "integer", "The number of entities in the entity list." )

/*
** Open gEntList library.
**
** Experiment: Source calls this library `Entities`; GMod calls the same thing
** `ents` (ents.FindByClass, ents.GetAll, ents.FindInSphere, ...).  Both names are
** published onto one table, which the CBaseFlex bindings (Entities.CreateClientEntity)
** merge into as well -- see luaL_register_entity_library.
*/
LUALIB_API int luaopen_Entities( lua_State *L )
{
    luaL_register_entity_library( L, Entities_luaRegistry );
    return 1;
}
