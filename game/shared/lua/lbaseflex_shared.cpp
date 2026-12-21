#include "cbase.h"
#include "gamestringpool.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "lbaseflex_shared.h"
#include "lbaseentity_shared.h"
#include "lbaseplayer_shared.h"
#include "mathlib/lvector.h"
#include "lvphysics_interface.h"
#ifdef CLIENT_DLL
#include "c_sceneentity.h"
#include "vcollide.h"
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "lua/hl2sb_flexmanipulator.h"
#include "tier0/memdbgon.h"
#include <model_types.h>

#ifdef CLIENT_DLL
static CClientSideEntityManager s_ClientSideEntityManager;
CClientSideEntityManager *g_pClientSideEntityManager = &s_ClientSideEntityManager;

CClientSideEntityManager::CClientSideEntityManager()
{
}

CClientSideEntityManager::~CClientSideEntityManager()
{
}

const model_t *OPGM_LoadClientModel( const char *name )
{
    if ( !name || !name[0] || V_stristr( name, ".bsp" ) )
        return NULL;

    // Inline brush models are already indexed by the current map. An invalid
    // index must never reach the file loader, which treats it as a fatal error.
    if ( name[0] == '*' )
    {
        const int index = modelinfo->GetModelIndex( name );
        return index != -1 ? modelinfo->GetModel( index ) : NULL;
    }

    // Dynamic model indices use normalized paths in a 256-byte buffer.
    char path[256];
    if ( Q_strlen( name ) >= sizeof( path ) )
        return NULL;
    Q_strncpy( path, name, sizeof( path ) );
    Q_FixSlashes( path, '/' );
    Q_strlower( path );
    name = path;

    // Only reuse live map precaches. A dynamic model may lose its last owner
    // during the level, so even a cache hit needs LoadModel's level reference.
    const int index = modelinfo->GetModelIndex( name );
    const model_t *model = index >= 0 ? modelinfo->GetModel( index ) : NULL;
    if ( model && modelinfo->GetStudiomodel( model ) )
        return model;

    model = engine->LoadModel( name, true );
    if ( !model )
        return NULL;

    // The prop factory also accepts names outside the studio model namespace.
    // Keep the loader's result, but don't register them as dynamic MDLs.
    if ( index == -1 && !Q_strncmp( name, "models/", 7 ) && V_stristr( name, ".mdl" ) &&
         modelinfo->RegisterDynamicModel( name, true ) == -1 )
        return NULL;
    return model;
}

// InitializeAsClientEntity only accepts indexed names. Loose models still
// have a loaded pointer that must survive until the creation callback.
static const char *OPGM_ClientModelInitName( C_BaseEntity *entity, const model_t *model )
{
    const char *name = modelinfo->GetModelName( model );
    if ( modelinfo->GetModelIndex( name ) != -1 )
        return name;
    entity->m_nModelIndex = -1;
    return NULL;
}

lua_CBaseFlex *CClientSideEntityManager::CreateClientSideEntity( const char *pszModelName, RenderGroup_t renderGroup )
{
    const model_t *pModel = OPGM_LoadClientModel( pszModelName );
    if ( !pModel )
        return NULL;

    lua_CBaseFlex *pClientSideEntity = new lua_CBaseFlex();
    const char *initName = OPGM_ClientModelInitName( pClientSideEntity, pModel );
    InitClientEntity( pClientSideEntity, pModel, renderGroup );

    if ( !pClientSideEntity->InitializeAsClientEntity( initName, renderGroup ) )
    {
        delete pClientSideEntity;
        DevWarning( "Failed to initialize clientside entity for model %s\n", pszModelName );
        return NULL;
    }

    return pClientSideEntity;
}

void CClientSideEntityManager::InitClientEntity( lua_CBaseFlex *pClientSideEntity, const model_t *pModel, RenderGroup_t renderGroup )
{
    pClientSideEntity->SetModelPointer( pModel );

    // HL2SB: upstream stores the render group in C_BaseEntity::m_RenderGroup.  HL2SB
    // has no such member -- GetRenderGroup() derives it from the render mode and the
    // model's translucency -- and the group is not lost anyway: it is passed straight
    // into InitializeAsClientEntity() below, which hands it to AddToLeafSystem().
    pClientSideEntity->m_nBody = 0;
    pClientSideEntity->m_nSkin = 0;
    pClientSideEntity->SetRenderMode( kRenderNormal );
    pClientSideEntity->m_nRenderFX = kRenderFxNone;
    pClientSideEntity->Interp_SetupMappings( pClientSideEntity->GetVarMapping() );
    pClientSideEntity->SetAbsOrigin( vec3_origin );
}
#endif

/*
** access functions (stack -> C)
*/

LUA_API lua_CBaseFlex *lua_tobaseflex( lua_State *L, int idx )
{
    CBaseHandle *hEntity =
        dynamic_cast< CBaseHandle * >( ( CBaseHandle * )lua_touserdata( L, idx ) );
    if ( hEntity == NULL )
        return NULL;
    IHandleEntity *pEntity = hEntity->Get();
    return dynamic_cast< lua_CBaseFlex * >( pEntity );
}

/*
** push functions (C -> stack)
**
** Preserve both the flex methods and the entity's userdata identity.
*/
void HL2SB_PushCachedTypedEntityHandle( lua_State *L, const CBaseHandle &handle, const char *metatable );

LUA_API void lua_pushbaseflex( lua_State *L, lua_CBaseFlex *pEntity )
{
    CBaseHandle handle;
    handle.Set( pEntity );
    HL2SB_PushCachedTypedEntityHandle( L, handle, LUA_CBASEFLEXLIBNAME );
}

#ifdef CLIENT_DLL
bool HL2SB_PushClientsideFlex( lua_State *L, CBaseEntity *pEntity )
{
    if ( !pEntity || pEntity->IsServerEntity() )
        return false;

    // A death ragdoll stays an Entity. Only ClientsideRagdoll promotes it
    // to CSEnt, and both lua_pushentity and lua_pushanimating reuse it.
    if ( dynamic_cast<C_ClientRagdoll *>( pEntity ) )
    {
        CBaseHandle handle;
        handle.Set( pEntity );
        HL2SB_PushCachedTypedEntityHandle( L, handle, LUA_BASEENTITYLIBNAME );
        return true;
    }

    lua_CBaseFlex *pFlex = dynamic_cast<lua_CBaseFlex *>( pEntity );
    if ( !pFlex )
        return false;

    luaL_getmetatable( L, LUA_CBASEFLEXLIBNAME );
    const bool bHasMetatable = lua_istable( L, -1 );
    lua_pop( L, 1 );
    if ( !bHasMetatable )
        return false;

    lua_pushbaseflex( L, pFlex );
    return true;
}
#endif

LUALIB_API lua_CBaseFlex *luaL_checkbaseflex( lua_State *L, int narg )
{
    lua_CBaseFlex *d = lua_tobaseflex( L, narg );

    if ( d == NULL ) /* avoid extra test when d is not 0 */
        luaL_argerror( L, narg, "CBaseFlex expected, got NULL entity" );

    return d;
}

LUA_REGISTRATION_INIT( CBaseFlex )

LUA_BINDING_BEGIN( CBaseFlex, GetFlexIdByName, "class", "Get flex ID by name." )
{
    lua_CBaseFlex *pEntity = LUA_BINDING_ARGUMENT( luaL_checkbaseflex, 1, "entity" );
    const char *szFlexName = LUA_BINDING_ARGUMENT( luaL_checkstring, 2, "flexName" );

    LocalFlexController_t iFlexController = pEntity->FindFlexController( szFlexName );

    lua_pushinteger( L, iFlexController );
    return 1;
}
LUA_BINDING_END( "integer", "Flex ID." )

LUA_BINDING_BEGIN( CBaseFlex, GetFlexWeight, "class", "Get flex weight." )
{
    lua_CBaseFlex *pEntity = LUA_BINDING_ARGUMENT( luaL_checkbaseflex, 1, "entity" );
    LocalFlexController_t iFlexController = ( LocalFlexController_t )( int )LUA_BINDING_ARGUMENT( luaL_checknumber, 2, "flexId" );

    lua_pushnumber( L, HL2SB_GetFlexWeight( pEntity, iFlexController ) );
    return 1;
}
LUA_BINDING_END( "number", "Flex weight." )

LUA_BINDING_BEGIN( CBaseFlex, SetFlexWeight, "class", "Set flex weight." )
{
    lua_CBaseFlex *pEntity = LUA_BINDING_ARGUMENT( luaL_checkbaseflex, 1, "entity" );
    LocalFlexController_t iFlexController = ( LocalFlexController_t )( int )LUA_BINDING_ARGUMENT( luaL_checknumber, 2, "flexId" );
    float flWeight = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "weight" );

    HL2SB_SetFlexWeight( pEntity, iFlexController, flWeight );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( CBaseFlex, HasFlexManipulator, "class", "Check if the entity has flex manipulator." )
{
    lua_CBaseFlex *pEntity = LUA_BINDING_ARGUMENT( luaL_checkbaseflex, 1, "entity" );

    lua_pushboolean( L, HL2SB_HasFlexManipulator( pEntity ) );
    return 1;
}
LUA_BINDING_END( "boolean", "True if the entity has flex manipulator." )

// Experiment; We only let CBaseEntity determine equality, which should be fine since they're pointers to the same entity. Disabled:
// LUA_BINDING_BEGIN( CBaseFlex, __eq, "class", "Equality operator." )
//{
//    lua_CBaseFlex *pEntityA = LUA_BINDING_ARGUMENT( luaL_checkbaseflex, 1, "entity" );
//    lua_CBaseFlex *pEntityB = LUA_BINDING_ARGUMENT( luaL_checkbaseflex, 2, "other" );
//
//    lua_pushboolean( L, pEntityA == pEntityB );
//    return 1;
//}
// LUA_BINDING_END( "boolean", "True if the entities are equal." )
//
// LUA_BINDING_BEGIN( CBaseFlex, __tostring, "class", "To string operator." )
//{
//    lua_CBaseFlex *pEntity = LUA_BINDING_ARGUMENT( lua_tobaseflex, 1, "entity" );
//
//    if ( pEntity == NULL )
//        lua_pushstring( L, "NULL" );
//    else
//        lua_pushfstring( L, "CBaseFlex: %d \"%s\"", pEntity->entindex(), pEntity->GetClassname() );
//
//    return 1;
//}
// LUA_BINDING_END( "string", "String representation of the entity." )

LUA_REGISTRATION_INIT( Entities )

#ifdef CLIENT_DLL
extern bool HL2SB_IsEntityUserdata( lua_State *L, int index );
extern void OPGM_QueueClientEntityRemoval( C_BaseEntity *entity, bool bCSEnt );
extern bool OPGM_IsRenderingFrame();

static C_BaseEntity *OPGM_CSEntArgument( lua_State *L, int index, bool allowNull )
{
    if ( allowNull && lua_isnoneornil( L, index ) )
        return NULL;
    if ( !HL2SB_IsEntityUserdata( L, index ) )
        luaL_typerror( L, index, "Entity" );
    C_BaseEntity *entity = lua_toentity( L, index );
    if ( !entity && !allowNull )
        luaL_error( L, "Tried to use a NULL entity!" );
    return entity;
}

static int OPGM_CSEntRemove( lua_State *L )
{
    C_BaseEntity *entity = OPGM_CSEntArgument( L, 1, true );
    if ( entity )
        OPGM_QueueClientEntityRemoval( entity, true );
    return 0;
}

static int OPGM_CSEntGC( lua_State *L )
{
    C_BaseEntity *entity = OPGM_CSEntArgument( L, 1, true );
    if ( entity && entity->entindex() == -1 )
    {
        OPGM_QueueClientEntityRemoval( entity, true );
        static_cast<CBaseHandle *>( lua_touserdata( L, 1 ) )->Term();
    }
    return 0;
}

static int OPGM_CSEntToString( lua_State *L )
{
    C_BaseEntity *entity = OPGM_CSEntArgument( L, 1, true );
    if ( !entity )
        lua_pushliteral( L, "[NULL CSEntity]" );
    else
        lua_pushfstring( L, "CSEntity [%s]", dynamic_cast<C_ClientRagdoll *>( entity ) ?
            "class C_ClientRagdoll" : entity->GetClassname() );
    return 1;
}

static int OPGM_CSEntIndex( lua_State *L )
{
    luaL_getmetatable( L, "CSEnt" );
    lua_pushvalue( L, 2 );
    lua_rawget( L, -2 );
    if ( !lua_isnil( L, -1 ) )
        return 1;
    lua_pop( L, 2 );

    luaL_getmetatable( L, LUA_BASEENTITYLIBNAME );
    lua_pushvalue( L, 2 );
    lua_rawget( L, -2 );
    if ( !lua_isnil( L, -1 ) || !OPGM_CSEntArgument( L, 1, true ) )
        return 1;
    lua_pop( L, 1 );

    // Preserve the Entity extension's instance table and legacy Owner lookup.
    lua_getfield( L, -1, "__index" );
    if ( !lua_isfunction( L, -1 ) || lua_tocfunction( L, -1 ) == OPGM_CSEntIndex )
        return 0;
    lua_pushvalue( L, 1 );
    lua_pushvalue( L, 2 );
    lua_call( L, 2, 1 );
    return 1;
}

static void OPGM_RegisterCSEnt( lua_State *L )
{
    luaL_newmetatable( L, "CSEnt" );
    lua_pushnil( L );
    lua_setfield( L, -2, "__name" );
    lua_pushliteral( L, "CSEnt" );
    lua_setfield( L, -2, "MetaName" );
    lua_pushinteger( L, 9 );
    lua_setfield( L, -2, "MetaID" );
    luaL_getmetatable( L, LUA_BASEENTITYLIBNAME );
    lua_getfield( L, -1, "__newindex" );
    lua_setfield( L, -3, "__newindex" );
    lua_setfield( L, -2, "MetaBaseClass" );
    lua_pushcfunction( L, OPGM_CSEntIndex );
    lua_setfield( L, -2, "__index" );
    lua_pushcfunction( L, OPGM_CSEntToString );
    lua_setfield( L, -2, "__tostring" );
    lua_pushcfunction( L, OPGM_CSEntGC );
    lua_setfield( L, -2, "__gc" );
    lua_pushcfunction( L, OPGM_CSEntRemove );
    lua_setfield( L, -2, "Remove" );
    lua_pop( L, 1 );
}

static int OPGM_PushCSEnt( lua_State *L, C_BaseEntity *entity )
{
    CBaseHandle handle;
    handle.Set( entity );
    HL2SB_PushCachedTypedEntityHandle( L, handle, "CSEnt" );
    return 1;
}

static int OPGM_ClientsideScene( lua_State *L )
{
    if ( OPGM_IsRenderingFrame() )
    {
        luasrc_LuaErrorMsg( "ClientsideScene cannot be called while rendering" );
        return 0;
    }

    CHandle<C_BaseFlex> actor = dynamic_cast<C_BaseFlex *>( OPGM_CSEntArgument( L, 2, false ) );
    if ( !actor.Get() )
        return 0;
    const char *filename = luaL_checkstring( L, 1 );
    C_SceneEntity *scene = new C_SceneEntity();
    if ( !scene->InitializeAsClientEntity( NULL, RENDER_GROUP_OTHER ) || !actor.Get() )
    {
        scene->Release();
        return 0;
    }

    scene->SetupClientOnlyScene( filename, actor.Get(), true );
    return OPGM_PushCSEnt( L, scene );
}

static int OPGM_ClientsideRagdoll( lua_State *L )
{
    const char *model = luaL_checkstring( L, 1 );
    if ( !model[0] || !model[1] )
        return 0;

    int group = RENDER_GROUP_OPAQUE_ENTITY;
    if ( lua_type( L, 2 ) == LUA_TNUMBER )
    {
        const double value = lua_tonumber( L, 2 );
        group = value >= 1 && value < 2147483648.0 ? MIN( (int)value, 13 ) : 1;
        if ( group == 6 )
            group = RENDER_GROUP_OPAQUE_ENTITY;
    }

    const model_t *loaded = OPGM_LoadClientModel( model );
    if ( !loaded )
        return 0;

    C_ClientRagdoll *ragdoll = new C_ClientRagdoll( false );
    // A freshly registered dynamic index can still be pending. Initialize
    // the studio state from the synchronous model just as ClientsideModel does.
    const char *initName = OPGM_ClientModelInitName( ragdoll, loaded );
    ragdoll->SetModelPointer( loaded );
    if ( !ragdoll->InitializeAsClientEntity( initName, (RenderGroup_t)group ) )
    {
        ragdoll->Release();
        return 0;
    }

    ragdoll->SetCollisionGroup( COLLISION_GROUP_DEBRIS );
    ragdoll->AddEffects( EF_NODRAW | EF_NOSHADOW );
    ragdoll->m_nRenderFX = kRenderFxRagdoll;

    // Props and missing models still expose a client ragdoll, without a
    // physics body. Its ClientThink requires an initialized ragdoll.
    const vcollide_t *collision = modelinfo->GetVCollide( ragdoll->GetModel() );
    if ( collision && collision->solidCount > 1 && ragdoll->GetModelPtr() )
    {
        matrix3x4_t previous[MAXSTUDIOBONES], current[MAXSTUDIOBONES], pose[MAXSTUDIOBONES];
        {
            C_BaseAnimating::AutoAllowBoneAccess access( true, false );
            ragdoll->GetRagdollInitBoneArrays( previous, current, pose, 0.0f );
        }
        if ( ragdoll->InitAsClientRagdoll( previous, current, pose, 0.0f ) )
            ragdoll->SetNextClientThink( CLIENT_THINK_ALWAYS );
    }
    if ( !ragdoll->IsRagdoll() )
    {
        ragdoll->SetSequence( -1 );
        ragdoll->SetPlaybackRate( 0.0f );
    }
    return OPGM_PushCSEnt( L, ragdoll );
}

static void OPGM_UpdateClientModelBounds( C_BaseEntity *entity )
{
    if ( !entity->GetModel() )
        return;
    Vector mins, maxs;
    modelinfo->GetModelBounds( entity->GetModel(), mins, maxs );
    entity->SetCollisionBounds( mins, maxs );
}

bool OPGM_SetClientsideModel( C_BaseEntity *entity, const char *name, bool bClientProp )
{
    if ( !bClientProp && !dynamic_cast<C_BaseFlex *>( entity ) )
        return false;
    if ( name[0] != '*' && !V_stristr( name, ".mdl" ) )
        return true;

    const model_t *model = OPGM_LoadClientModel( name );
    if ( !model )
        return true;

    if ( entity->GetModel() != model )
    {
        // Clear only the stale index before OnNewModel. Installing a null
        // pointer in between would remove the renderable and its shadow.
        entity->m_nModelIndex = -1;
        entity->SetModelPointer( model );
    }
    // Keep the name supplied to Lua distinct from the normalized cache key.
    const int index = modelinfo->GetModelIndex( modelinfo->GetModelName( model ) );
    if ( index != -1 )
        entity->SetModelByIndex( index );
    entity->SetModelName( AllocPooledString( name ) );
    OPGM_UpdateClientModelBounds( entity );
    return true;
}

static int HL2SB_ClientsideModel( lua_State *L )
{
    const char *model = luaL_checkstring( L, 1 );
    if ( !model[0] || !model[1] )
        return 0;

    int group = RENDER_GROUP_OTHER;
    if ( lua_type( L, 2 ) == LUA_TNUMBER )
    {
        double value = lua_tonumber( L, 2 );
        int requested = value >= -2147483648.0 && value < 2147483648.0 ? (int)value : -1;
        if ( requested <= 0 )
            group = 1;
        else if ( requested == 6 )
            group = 7;
        else if ( requested <= 13 )
            group = requested;
    }

    lua_CBaseFlex *entity = g_pClientSideEntityManager->CreateClientSideEntity( model, (RenderGroup_t)group );
    if ( !entity )
        return 0;
    entity->SetCollisionGroup( COLLISION_GROUP_DEBRIS );
    OPGM_UpdateClientModelBounds( entity );
    return OPGM_PushCSEnt( L, entity );
}

LUA_BINDING_BEGIN( Entities, CreateClientEntity, "library", "Create a clientside entity with the specified model.", "client" )
{
    const char *pszModelName = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "model" );
    int renderGroup = ( int )LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optnumber, 2, RENDER_GROUP_OTHER, "renderGroup" );

    if ( pszModelName == NULL )
    {
        luaL_error( L, "ClientsideModel: Invalid model name" );
        return 0;
    }

    lua_CBaseFlex *pEntity = g_pClientSideEntityManager->CreateClientSideEntity( pszModelName, ( RenderGroup_t )renderGroup );
    if ( pEntity == NULL )
    {
        // HL2SB (2026-09-25): a failed creation must reach Lua as an error
        // (hooks run inside pcall, so this is one console message), not as a
        // NULL entity that every later method call dereferences.
        luaL_error( L, "ClientsideModel: failed to create clientside entity for model '%s'", pszModelName );
        return 0;
    }
    lua_pushbaseflex( L, pEntity );

    return 1;
}
LUA_BINDING_END( "Entity", "Clientside model entity." )
#endif

/*
** HL2SB: a clientside model is still an animating entity, so the flex metatable
** answers from its own table first and then hands over to the CBaseAnimating
** __index, which walks on to CBaseEntity -- the same chain CBasePlayer uses.
** Upstream gets this for free from their single-instance metatable inheritance.
*/
static int CBaseFlex___index( lua_State *L )
{
    lua_getmetatable( L, 1 );
    lua_pushvalue( L, 2 );
    lua_rawget( L, -2 );
    if ( !lua_isnil( L, -1 ) )
        return 1;
    lua_pop( L, 2 );

    luaL_getmetatable( L, LUA_BASEANIMATINGLIBNAME );
    if ( lua_istable( L, -1 ) )
    {
        lua_getfield( L, -1, "__index" );
        if ( lua_isfunction( L, -1 ) )
        {
            lua_pushvalue( L, 1 );
            lua_pushvalue( L, 2 );
            lua_call( L, 2, 1 );
            return 1;
        }
    }

    lua_pushnil( L );
    return 1;
}

/*
** HL2SB: GMod entities accept arbitrary field writes, and GMod's own player model
** selector relies on it:
**
**     mdl.Entity.GetPlayerColor = function() return Vector( GetConVarString( "cl_playercolor" ) ) end
**     (garrysmod/gamemodes/sandbox/gamemode/editor_player.lua, UpdateFromConvars)
**
** The CBaseFlex metatable below only ever got an __index chain, so that assignment
** raised
**
**     hl2sb_playermodel_gmod.lua:444: attempt to index a CBaseFlex value (field 'Entity')
**
** and aborted BuildEditor() half way through: the Bodygroups sliders, the colour
** callbacks and the preview tint that follow that line never ran (2026-09-17).
**
** Delegate to CBaseAnimating's __newindex, which stores unknown fields in the entity's
** own Lua table - the same handler a scripted entity gets
** (game/client/lua/lc_baseanimating.cpp, game/server/lua/lbaseanimating.cpp).
*/
static int CBaseFlex___newindex( lua_State *L )
{
    luaL_getmetatable( L, LUA_BASEANIMATINGLIBNAME );

    if ( lua_istable( L, -1 ) )
    {
        lua_getfield( L, -1, "__newindex" );

        if ( lua_isfunction( L, -1 ) )
        {
            lua_pushvalue( L, 1 );
            lua_pushvalue( L, 2 );
            lua_pushvalue( L, 3 );
            lua_call( L, 3, 0 );
            return 0;
        }

        lua_pop( L, 1 ); /* the nil field */
    }

    lua_pop( L, 1 ); /* the metatable */

    /* Unreachable while CBaseAnimating installs the handler; keep the message the
    ** engine used to raise so the failure is still recognisable. */
    luaL_error( L, "attempt to index a CBaseFlex value" );
    return 0;
}

/*
** Open CBaseFlex object
*/
LUALIB_API int luaopen_CBaseFlex_shared( lua_State *L )
{
    LUA_PUSH_NEW_METATABLE( L, LUA_CBASEFLEXLIBNAME );

    LUA_REGISTRATION_COMMIT( CBaseFlex );

    lua_pushvalue( L, -1 );           /* push metatable */
    lua_setfield( L, -2, "__index" ); /* default __index = metatable */
    lua_pushcfunction( L, CBaseFlex___index );
    lua_setfield( L, -2, "__index" ); /* ... replaced by the chain above */
    lua_pushcfunction( L, CBaseFlex___newindex );
    lua_setfield( L, -2, "__newindex" ); /* field writes -> entity's Lua table */
    luaL_getmetatable( L, LUA_BASEENTITYLIBNAME );
    lua_getfield( L, -1, "__tostring" );
    lua_setfield( L, -3, "__tostring" );
    lua_pop( L, 1 );
    lua_pushstring( L, "entity" );
    lua_setfield( L, -2, "__type" );
    lua_pop( L, 1 );  /* drop the metatable; the entity table is the return value */

    luaL_register_entity_library( L, Entities_luaRegistry );

#ifdef CLIENT_DLL
    OPGM_RegisterCSEnt( L );
    lua_pushcfunction( L, OPGM_ClientsideScene );
    lua_setglobal( L, "ClientsideScene" );
    lua_pushcfunction( L, HL2SB_ClientsideModel );
    lua_setglobal( L, "ClientsideModel" );
    lua_pushcfunction( L, OPGM_ClientsideRagdoll );
    lua_setglobal( L, "ClientsideRagdoll" );
#endif

    return 1;
}
