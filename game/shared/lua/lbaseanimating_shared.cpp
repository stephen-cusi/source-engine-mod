//=============================================================================//
//
// Purpose: CBaseAnimating bindings, ported from Experiment: Source
//          (src/game/shared/lbaseanimating_shared.cpp).
//
//          This is a partial port.  Upstream's file holds 78 bindings and 59 of
//          them already exist in HL2SB's per-realm animating bindings
//          (game/client/lua/lc_baseanimating.cpp, game/server/lua/lbaseanimating.cpp),
//          which are the more complete set (136 methods).  Only the 14 below are
//          new, and they are the ones ported here -- copying the whole file would
//          have overwritten 59 working bindings with their upstream equivalents for
//          no gain.  They are added to the same CBaseAnimating metatable by
//          luaopen_CBaseAnimating_shared().
//
//          Not ported, because HL2SB's C_BaseAnimating/CBaseAnimating has no such
//          API (Experiment: Source added it, and it is a real feature rather than a
//          binding -- GMod's Entity:SetMaterial / GetMaterials):
//            * SetMaterialOverride / GetMaterialOverride
//            * SetSubMaterialOverride / GetSubMaterialOverride
//          and GetRagdollOwner, which needs their ragdoll's GetRagdollPlayer().
//
//=============================================================================//

#include "cbase.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "mathlib/lvector.h"
#include "lbaseentity_shared.h"
#include "baseviewmodel_shared.h"
#include "basecombatweapon_shared.h"
#include "animation.h"
#include "bone_setup.h"
#include "vstdlib/random.h"
#include <limits.h>
#ifdef CLIENT_DLL
#include "c_baseanimatingoverlay.h"
#include "c_baseflex.h"
#include "lc_baseanimating.h"
#if defined( HL2MP )
#include "hl2mp/c_hl2mp_player.h"
#endif
#else
#include "BaseAnimatingOverlay.h"
#include "lbaseanimating.h"
#endif
#include <istudiorender.h>
#include <materialsystem/limaterial.h>

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

LUA_REGISTRATION_INIT( CBaseAnimating )

#ifndef CLIENT_DLL
// A lighting-origin entity is stored on animating entities and networked by
// CBaseAnimating. Non-animating entities accept this operation as a no-op.
int HL2SB_EntitySetLightingOriginEntity( lua_State *L )
{
    CBaseEntity *entity = luaL_checkentity( L, 1 );
    CBaseAnimating *animating = entity->GetBaseAnimating();
    if ( !animating ) return 0;
    CBaseEntity *origin = NULL;
    if ( !lua_isnoneornil( L, 2 ) ) {
        if ( !lua_isuserdata( L, 2 ) )
            return luaL_argerror( L, 2, "Entity expected" );
        origin = lua_toentity( L, 2 );
    }
    animating->SetLightingOrigin( origin );
    return 0;
}
#endif

static mstudiohitboxset_t *LuaHitBoxSet( lua_State *L, int *box )
{
    lua_CBaseEntity *entity = luaL_checkentity( L, 1 );
    lua_CBaseAnimating *animating = entity->GetBaseAnimating();
    if ( !animating || entity->IsMarkedForDeletion() ) return NULL;
    CStudioHdr *header = animating->GetModelPtr();
    if ( !header ) return NULL;

    const double boxValue = box ? luaL_checknumber( L, 2 ) : 0;
    const double setValue = luaL_checknumber( L, box ? 3 : 2 );
    const int count = header->numhitboxsets();
    if ( count <= 0 || !( setValue > -1 && setValue < count ) )
        return NULL;
    mstudiohitboxset_t *hitboxSet = header->pHitboxSet( (int)setValue );
    if ( box ) {
        if ( !hitboxSet || hitboxSet->numhitboxes <= 0 ||
             !( boxValue > -1 && boxValue < hitboxSet->numhitboxes ) ) return NULL;
        *box = (int)boxValue;
    }
    return hitboxSet;
}

LUA_BINDING_BEGIN( CBaseAnimating, GetHitBoxCount, "class", "Gets the hitbox count in a model hitbox set." )
{
    mstudiohitboxset_t *set = LuaHitBoxSet( L, NULL );
    lua_pushnumber( L, set ? set->numhitboxes : 0 );
    return 1;
}
LUA_BINDING_END( "number", "Hitbox count" )

LUA_BINDING_BEGIN( CBaseAnimating, GetHitBoxBounds, "class", "Gets hitbox bounds in bone space." )
{
    int box;
    mstudiohitboxset_t *set = LuaHitBoxSet( L, &box );
    if ( !set ) return 0;
    const mstudiobbox_t *bounds = set->pHitbox( box );
    lua_pushvector( L, bounds->bbmin );
    lua_pushvector( L, bounds->bbmax );
    return 2;
}
LUA_BINDING_END( "Vector, Vector", "Minimum and maximum bounds" )

LUA_BINDING_BEGIN( CBaseAnimating, GetHitBoxBone, "class", "Gets the bone associated with a hitbox." )
{
    int box;
    mstudiohitboxset_t *hitboxSet = LuaHitBoxSet( L, &box );
    if ( !hitboxSet ) return 0;
    lua_pushnumber( L, hitboxSet->pHitbox( box )->bone );
    return 1;
}
LUA_BINDING_END( "number", "The associated bone index" )

LUA_BINDING_BEGIN( CBaseAnimating, GetSequenceList, "class", "Gets the model sequence names." )
{
    lua_CBaseEntity *entity = luaL_checkentity( L, 1 );
    lua_CBaseAnimating *animating = entity->GetBaseAnimating();
    if ( !animating || entity->IsMarkedForDeletion() ) return 0;
    CStudioHdr *header = animating->GetModelPtr();
    if ( !header ) return 0;

    lua_createtable( L, 0, header->GetNumSeq() );
    for ( int i = 0; i < header->GetNumSeq(); ++i ) {
        lua_pushstring( L, header->pSeqdesc( i ).pszLabel() );
        lua_rawseti( L, -2, i );
    }
    return 1;
}
LUA_BINDING_END( "table", "Sequence names indexed from zero" )

// HL2SB (2026-10-16) GMod compat: the tolerant self-resolution used by the
// bindings below.  GMod keeps ONE entity method table, so any of these methods
// can be reached with a NON-animating self: a trace result (worldspawn, a
// brush entity) resolves them through the metatable chain installed in
// lua/includes/extensions/gmod_globals.lua (setmetatable on the CBaseEntity
// metatable), and the reference bindings guard on GetBaseAnimating() instead
// of raising.  Proven against GMod win64:
//   client.dll 0x180112D40 GetBodyGroups  -> empty table when no animating
//   client.dll 0x1801133A0 GetBoneCount   -> pushes 0
//   client.dll 0x180128B60 SkinCount      -> returns no values
//   server.dll 0x18018D2C0 GetBodyGroups  -> FUN_18018CFA0, empty table
//   server.dll 0x18018D900 GetBoneCount   -> pushes 0
//   server.dll 0x1801A34A0 SkinCount      -> pushes 0 / no values
// The strict luaL_checkanimating raised "CBaseAnimating expected, got NULL
// entity" for those valid-but-not-animating entities, and that raise is what
// aborted the C menu's property build on worldspawn (the bodygroups filter).
static lua_CBaseAnimating *HL2SB_AnimatingArg (lua_State *L, int narg) {
    lua_CBaseEntity *pEntity = lua_toentity(L, narg);
    return (pEntity != NULL) ? pEntity->GetBaseAnimating() : NULL;
}

LUA_BINDING_BEGIN( CBaseAnimating, GetSequenceMoveDist, "class", "Gets the distance travelled over a sequence." )
{
    lua_CBaseEntity *pEntity = luaL_checkentity( L, 1 );
    lua_CBaseAnimating *pAnimating = pEntity && !pEntity->IsMarkedForDeletion() ? pEntity->GetBaseAnimating() : NULL;
    float flDistance = 0.0f;
    if ( pAnimating )
    {
        const double flSequence = luaL_checknumber( L, 2 );
        CStudioHdr *pHdr = pAnimating->GetModelPtr();
        if ( pHdr && pHdr->SequencesAvailable() && flSequence >= 0 && flSequence < pHdr->GetNumSeq() )
            flDistance = pAnimating->GetSequenceMoveDist( pHdr, (int)flSequence );
    }
    lua_pushnumber( L, flDistance );
    return 1;
}
LUA_BINDING_END( "number", "Sequence movement distance" )

#ifndef CLIENT_DLL
LUA_BINDING_BEGIN( CBaseAnimating, GetGroundSpeedVelocity, "class", "Gets the ground velocity of the entity." )
{
    lua_CBaseAnimating *pAnimating = HL2SB_AnimatingArg( L, 1 );
    if ( !pAnimating )
        return 0;

    lua_pushvector( L, pAnimating->GetGroundSpeedVelocity() );
    return 1;
}
LUA_BINDING_END( "Vector", "Ground speed velocity" )
#endif

LUA_BINDING_BEGIN( CBaseAnimating, GetSequenceInfo, "class", "Gets a model sequence descriptor." )
{
    lua_CBaseAnimating *animating = HL2SB_AnimatingArg( L, 1 );
    const double index = luaL_checknumber( L, 2 );
    CStudioHdr *header = animating ? animating->GetModelPtr() : NULL;
    if ( !header || !header->SequencesAvailable() || !( index >= 0 && index < header->GetNumSeq() ) )
        return 0;

    const int sequence = (int)index;
    const int activity = ::GetSequenceActivity( header, sequence );
    const mstudioseqdesc_t &desc = header->pSeqdesc( sequence );
    lua_createtable( L, 0, 19 );
    lua_pushstring( L, desc.pszLabel() ); lua_setfield( L, -2, "label" );
    lua_pushstring( L, desc.pszActivityName() ); lua_setfield( L, -2, "activityname" );
    lua_pushinteger( L, desc.flags ); lua_setfield( L, -2, "flags" );
    lua_pushinteger( L, activity ); lua_setfield( L, -2, "activity" );
    lua_pushinteger( L, desc.actweight ); lua_setfield( L, -2, "actweight" );
    lua_pushinteger( L, desc.numevents ); lua_setfield( L, -2, "numevents" );
    lua_pushvector( L, desc.bbmin ); lua_setfield( L, -2, "bbmin" );
    lua_pushvector( L, desc.bbmax ); lua_setfield( L, -2, "bbmax" );
    lua_pushinteger( L, desc.numblends ); lua_setfield( L, -2, "numblends" );
    lua_pushnumber( L, desc.fadeintime ); lua_setfield( L, -2, "fadeintime" );
    lua_pushnumber( L, desc.fadeouttime ); lua_setfield( L, -2, "fadeouttime" );
    lua_pushinteger( L, desc.localentrynode ); lua_setfield( L, -2, "localentrynode" );
    lua_pushinteger( L, desc.localexitnode ); lua_setfield( L, -2, "localexitnode" );
    lua_pushinteger( L, desc.nodeflags ); lua_setfield( L, -2, "nodeflags" );
    lua_pushnumber( L, desc.lastframe ); lua_setfield( L, -2, "lastframe" );
    lua_pushinteger( L, desc.nextseq ); lua_setfield( L, -2, "nextseq" );
    lua_pushinteger( L, desc.pose ); lua_setfield( L, -2, "pose" );
    lua_pushinteger( L, desc.cycleposeindex ); lua_setfield( L, -2, "cycleposeindex" );

    lua_newtable( L );
    const studiohdr_t *source = header->pSeqStudioHdr( sequence );
    const int width = desc.groupsize[0];
    const int height = desc.groupsize[1];
    const int64 blendOffset = reinterpret_cast<const byte *>( &desc ) - reinterpret_cast<const byte *>( source )
        + (int64)desc.animindexindex;
    if ( width > 0 && height > 0 && blendOffset >= 0 &&
         (int64)width * height <= ( source->length - blendOffset ) / (int)sizeof(short) )
    {
        int entry = 1;
        for ( int x = 0; x < width; ++x )
        {
            for ( int y = 0; y < height; ++y, ++entry )
            {
                const int localAnim = desc.anim( x, y );
                if ( localAnim >= 0 && localAnim < source->numlocalanim )
                {
                    lua_pushinteger( L, header->iRelativeAnim( sequence, localAnim ) );
                    lua_rawseti( L, -2, entry );
                }
            }
        }
    }
    lua_setfield( L, -2, "anims" );
    return 1;
}
LUA_BINDING_END( "table", "Sequence descriptor" )

LUA_BINDING_BEGIN( CBaseAnimating, GetAnimInfo, "class", "Gets a model animation descriptor." )
{
    lua_CBaseAnimating *animating = HL2SB_AnimatingArg( L, 1 );
    const double index = luaL_checknumber( L, 2 );
    CStudioHdr *header = animating ? animating->GetModelPtr() : NULL;
    if ( !header || !header->SequencesAvailable() ) return 0;
    const virtualmodel_t *model = header->GetVirtualModel();
    const int count = model ? model->m_anim.Count() : header->GetRenderHdr()->numlocalanim;
    if ( !( index >= 0 && index < count ) ) return 0;

    const mstudioanimdesc_t &desc = header->pAnimdesc( (int)index );
    lua_createtable( L, 0, 4 );
    lua_pushstring( L, desc.pszName() ); lua_setfield( L, -2, "label" );
    lua_pushnumber( L, desc.fps ); lua_setfield( L, -2, "fps" );
    lua_pushinteger( L, desc.flags ); lua_setfield( L, -2, "flags" );
    lua_pushinteger( L, desc.numframes ); lua_setfield( L, -2, "numframes" );
    return 1;
}
LUA_BINDING_END( "table", "Animation descriptor" )

#ifdef CLIENT_DLL
typedef C_AnimationLayer LuaAnimationLayer;
#else
typedef CAnimationLayer LuaAnimationLayer;
#endif

static LuaAnimationLayer *GetLuaAnimationLayer( CBaseAnimatingOverlay *overlay, double index )
{
    if ( !overlay || !( index >= 0 && index < CBaseAnimatingOverlay::MAX_OVERLAYS ) )
        return NULL;
    const int layer = (int)index;
#ifdef CLIENT_DLL
    if ( layer >= overlay->GetNumAnimOverlays() )
        return NULL;
    LuaAnimationLayer *result = overlay->GetAnimOverlay( layer );
    return result && result->m_nOrder >= 0 && result->m_nOrder < CBaseAnimatingOverlay::MAX_OVERLAYS ? result : NULL;
#else
    return overlay->IsValidLayer( layer ) ? overlay->GetAnimOverlay( layer ) : NULL;
#endif
}

static CBaseAnimatingOverlay *GetLuaAnimationOverlay( lua_State *L )
{
    return dynamic_cast<CBaseAnimatingOverlay *>( HL2SB_AnimatingArg( L, 1 ) );
}

static CBaseAnimatingOverlay *CheckLuaAnimationOverlay( lua_State *L )
{
    CBaseEntity *entity = luaL_checkentity( L, 1 );
    if ( entity->IsMarkedForDeletion() )
        return NULL;

    return dynamic_cast<CBaseAnimatingOverlay *>( entity );
}

static int GetLuaAnimationLayerIndex( lua_State *L )
{
    const double index = lua_tonumber( L, 2 );
    return ( index > -1.0 && index < CBaseAnimatingOverlay::MAX_OVERLAYS ) ? static_cast<int>( index ) : -1;
}

int HL2SB_EntityGetLayerDuration( lua_State *L )
{
    CBaseAnimatingOverlay *overlay = CheckLuaAnimationOverlay( L );
    float duration = 0.0f;
    if ( overlay )
    {
        const int index = GetLuaAnimationLayerIndex( L );
#ifdef CLIENT_DLL
        const LuaAnimationLayer *layer = GetLuaAnimationLayer( overlay, index );
        if ( layer )
        {
            duration = overlay->SequenceDuration( layer->m_nSequence );
            const float rate = layer->m_flPlaybackRate;
            if ( rate != 0.0f )
                duration = ( 1.0f - layer->m_flCycle ) * duration / rate;
        }
#else
        duration = overlay->GetLayerDuration( index );
#endif
    }
    lua_pushnumber( L, duration );
    return 1;
}

int HL2SB_EntitySetLayerDuration( lua_State *L )
{
    CBaseAnimatingOverlay *overlay = CheckLuaAnimationOverlay( L );
    if ( !overlay )
        return 0;

    const int index = GetLuaAnimationLayerIndex( L );
    const float duration = lua_tonumber( L, 3 );
#ifdef CLIENT_DLL
    LuaAnimationLayer *layer = GetLuaAnimationLayer( overlay, index );
    if ( layer && duration > 0.0f )
        layer->m_flPlaybackRate = overlay->SequenceDuration( layer->m_nSequence ) / duration;
#else
    overlay->SetLayerDuration( index, duration );
#endif
    return 0;
}

#ifndef CLIENT_DLL
int HL2SB_EntitySetLayerLooping( lua_State *L )
{
    CBaseAnimatingOverlay *overlay = CheckLuaAnimationOverlay( L );
    if ( overlay )
        overlay->SetLayerLooping( GetLuaAnimationLayerIndex( L ), lua_toboolean( L, 3 ) != 0 );
    return 0;
}
#endif

LUA_BINDING_BEGIN( CBaseAnimating, GetLayerSequence, "class", "Gets the sequence of an animation layer." )
{
    CBaseAnimatingOverlay *overlay = GetLuaAnimationOverlay( L );
    if ( !overlay ) return 0;
    LuaAnimationLayer *layer = GetLuaAnimationLayer( overlay, luaL_checknumber( L, 2 ) );
    lua_pushinteger( L, layer ? (int)layer->m_nSequence : 0 );
    return 1;
}
LUA_BINDING_END( "number", "Sequence index" )

LUA_BINDING_BEGIN( CBaseAnimating, GetLayerCycle, "class", "Gets the current animation layer cycle." )
{
    CBaseAnimatingOverlay *overlay = GetLuaAnimationOverlay( L );
    if ( !overlay ) return 0;
    LuaAnimationLayer *layer = GetLuaAnimationLayer( overlay, luaL_checknumber( L, 2 ) );
    lua_pushnumber( L, layer ? (float)layer->m_flCycle : 0.0f );
    return 1;
}
LUA_BINDING_END( "number", "Layer cycle" )

LUA_BINDING_BEGIN( CBaseAnimating, GetLayerWeight, "class", "Gets the animation layer weight." )
{
    CBaseAnimatingOverlay *overlay = GetLuaAnimationOverlay( L );
    LuaAnimationLayer *layer = overlay ? GetLuaAnimationLayer( overlay, luaL_checknumber( L, 2 ) ) : NULL;
    lua_pushnumber( L, layer ? (float)layer->m_flWeight : 0.0f );
    return 1;
}
LUA_BINDING_END( "number", "Layer weight" )

LUA_BINDING_BEGIN( CBaseAnimating, GetLayerPlaybackRate, "class", "Gets the animation layer playback rate." )
{
    CBaseAnimatingOverlay *overlay = GetLuaAnimationOverlay( L );
    LuaAnimationLayer *layer = overlay ? GetLuaAnimationLayer( overlay, luaL_checknumber( L, 2 ) ) : NULL;
    lua_pushnumber( L, layer ? static_cast<float>( layer->m_flPlaybackRate ) : 1.0f );
    return 1;
}
LUA_BINDING_END( "number", "Layer playback rate" )

LUA_BINDING_BEGIN( CBaseAnimating, SetLayerSequence, "class", "Sets the sequence of an animation layer." )
{
    CBaseAnimatingOverlay *overlay = GetLuaAnimationOverlay( L );
    LuaAnimationLayer *layer = GetLuaAnimationLayer( overlay, luaL_checknumber( L, 2 ) );
    const double index = luaL_checknumber( L, 3 );
    CStudioHdr *header = layer ? overlay->GetModelPtr() : NULL;
    if ( header && index >= 0 && index < header->GetNumSeq() )
        layer->m_nSequence = (int)index;
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( CBaseAnimating, SetLayerCycle, "class", "Sets the current animation layer cycle." )
{
    CBaseAnimatingOverlay *overlay = GetLuaAnimationOverlay( L );
    const double index = luaL_checknumber( L, 2 );
    LuaAnimationLayer *layer = GetLuaAnimationLayer( overlay, index );
    const float cycle = luaL_checknumber( L, 3 );
    if ( layer && IsFinite( cycle ) )
#ifdef CLIENT_DLL
        layer->m_flCycle = cycle;
#else
        overlay->SetLayerCycle( (int)index, cycle );
#endif
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( CBaseAnimating, SetLayerBlendIn, "class", "Sets the layer blend-in fraction." )
{
    CBaseAnimatingOverlay *overlay = CheckLuaAnimationOverlay( L );
    const int index = GetLuaAnimationLayerIndex( L );
    LuaAnimationLayer *layer = GetLuaAnimationLayer( overlay, index );
    if ( !layer )
        return 0;
    const float blend = luaL_checknumber( L, 3 );
#ifdef CLIENT_DLL
    layer->m_flBlendIn = blend;
#else
    overlay->SetLayerBlendIn( index, blend );
#endif
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( CBaseAnimating, SetLayerBlendOut, "class", "Sets the layer blend-out fraction." )
{
    CBaseAnimatingOverlay *overlay = CheckLuaAnimationOverlay( L );
    const int index = GetLuaAnimationLayerIndex( L );
    LuaAnimationLayer *layer = GetLuaAnimationLayer( overlay, index );
    if ( !layer )
        return 0;
    const float blend = luaL_checknumber( L, 3 );
#ifdef CLIENT_DLL
    layer->m_flBlendOut = blend;
#else
    overlay->SetLayerBlendOut( index, blend );
#endif
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( CBaseAnimating, SetLayerWeight, "class", "Sets the animation layer weight." )
{
    CBaseAnimatingOverlay *overlay = GetLuaAnimationOverlay( L );
    const double index = luaL_checknumber( L, 2 );
    LuaAnimationLayer *layer = GetLuaAnimationLayer( overlay, index );
    const float weight = luaL_checknumber( L, 3 );
    if ( layer && IsFinite( weight ) )
#ifdef CLIENT_DLL
        layer->m_flWeight = weight;
#else
        overlay->SetLayerWeight( (int)index, weight );
#endif
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( CBaseAnimating, SetLayerPlaybackRate, "class", "Sets the animation layer playback rate." )
{
    LuaAnimationLayer *layer = GetLuaAnimationLayer( GetLuaAnimationOverlay( L ), luaL_checknumber( L, 2 ) );
    const float rate = luaL_checknumber( L, 3 );
    if ( layer && IsFinite( rate ) )
        layer->m_flPlaybackRate = rate;
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( CBaseAnimating, GetBoneCount, "class", "Get the amount of bones this entity has in its model." )
{
    lua_CBaseAnimating *pAnimating = HL2SB_AnimatingArg( L, 1 );

    // GMod answer for a non-animating self or one without a studio model: 0,
    // not an error and not nil -- scripts compare the result
    // (properties/bone_manipulate.lua:14 `if ( bonecount <= 1 )`).
    if ( pAnimating == NULL )
    {
        lua_pushinteger( L, 0 );
        return 1;
    }

    CStudioHdr *pstudiohdr = pAnimating->GetModelPtr();

    if ( !pstudiohdr )
    {
        lua_pushinteger( L, 0 );
        return 1;
    }

    lua_pushinteger( L, pstudiohdr->numbones() );

    return 1;
}
LUA_BINDING_END( "integer", "The amount of bones" )

LUA_BINDING_BEGIN( CBaseAnimating, GetModelName, "class", "Get the model path of the entity" )
{
    lua_CBaseAnimating *pAnimating = LUA_BINDING_ARGUMENT( luaL_checkanimating, 1, "entity" );

    CStudioHdr *pstudiohdr = pAnimating->GetModelPtr();

    if ( !pstudiohdr )
    {
        lua_pushstring( L, "models/error.mdl" );
    }
    else
    {
        lua_pushstring( L, pstudiohdr->pszName() );
    }

    return 1;
}
LUA_BINDING_END( "string", "The model name" )

// HL2SB (2026-10-16) GMod compat: tolerant self, like the family above.
// GMod's GetNumBodyGroups (client.dll 0x1801199B0, server.dll 0x180193E90)
// pushes 0 when the self is not an animating entity; it never raises.
LUA_BINDING_BEGIN( CBaseAnimating, GetBodyGroupsCount, "class", "Get the number of bodygroups" )
{
    lua_CBaseAnimating *pAnimating = HL2SB_AnimatingArg( L, 1 );

    lua_pushinteger( L, ( pAnimating != NULL ) ? pAnimating->GetNumBodyGroups() : 0 );

    return 1;
}
LUA_BINDING_END( "integer", "The number of bodygroups this model has" )

LUA_BINDING_BEGIN( CBaseAnimating, InvalidateModelCache, "class", "Invalidate the model cache." )
{
    lua_CBaseAnimating *pAnimating = LUA_BINDING_ARGUMENT( luaL_checkanimating, 1, "entity" );

    pAnimating->InvalidateMdlCache();

    return 0;
}
LUA_BINDING_END()


LUA_BINDING_BEGIN( CBaseAnimating, SetBodyGroups, "class", "Set the bodygroup values by the bodygroup string. Each hexadecimal character represents the bodygroup at its index, e.g: 0a00001 sets bodygroup 1 to 10(a) and bodygroup 6 to 1, the rest are set to 0" )
{
    lua_CBaseAnimating *pAnimating = LUA_BINDING_ARGUMENT( luaL_checkanimating, 1, "entity" );

    const char *pBodyGroups = LUA_BINDING_ARGUMENT( luaL_checkstring, 2, "bodyGroupString" );
    int iNumGroups = Q_strlen( pBodyGroups );

    if ( iNumGroups <= 0 )
        return 0;

    int nMaxGroups = pAnimating->GetNumBodyGroups();

    for ( int iGroup = 0; iGroup < iNumGroups && iGroup < nMaxGroups; ++iGroup )
    {
        char c = pBodyGroups[iGroup];
        int iValue = 0;

        if ( c >= '0' && c <= '9' )
        {
            iValue = c - '0';  // 0 - 9
        }
        else if ( c >= 'a' && c <= 'z' )
        {
            iValue = c - 'a' + 10;  // 10 - 35
        }

        pAnimating->SetBodygroup( iGroup, iValue );
    }

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( CBaseAnimating, SetBodygroup, "class", "Sets one bodygroup's value on the entity's model. GMod Entity:SetBodygroup( bodygroup, value )." )
{
    // HL2SB (2026-10-16) GMod compat: tolerant self.  GMod's SetBodygroup
    // (client.dll 0x180122B40) returns with no effect for a non-animating
    // self; the property receiver (lua/autorun/properties/bodygroups.lua:124)
    // writes through this method after its Filter passed, so an entity that
    // lost its animating class between open and click must not raise.
    lua_CBaseAnimating *pAnimating = HL2SB_AnimatingArg( L, 1 );

    if ( pAnimating == NULL )
        return 0;

    // GMod checks the values as Lua numbers, so numeric strings are accepted.
    // Convert to nonnegative indices after checking the range for int.
    const double value = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "value" );
    const double bodyGroup = LUA_BINDING_ARGUMENT( luaL_checknumber, 2, "bodyGroup" );
    const int bodyGroupIndex = bodyGroup > 0.0 && bodyGroup < 2147483648.0 ? static_cast<int>( bodyGroup ) : 0;
    const int subModelIndex = value > 0.0 && value < 2147483648.0 ? static_cast<int>( value ) : 0;
    pAnimating->SetBodygroup( bodyGroupIndex, subModelIndex );

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( CBaseAnimating, GetBodyGroupsAsString, "class", "Get the bodygroup values as a string of hexadecimal values. Each hexadecimal character represents the bodygroup at its index, e.g: 0a00001 means bodygroup 1 is 10(a) and bodygroup 6 is 1, the rest are 0" )
{
    lua_CBaseAnimating *pAnimating = LUA_BINDING_ARGUMENT( luaL_checkanimating, 1, "entity" );
    int nMaxGroups = pAnimating->GetNumBodyGroups();

    char *pBodyGroups = ( char * )_alloca( nMaxGroups + 1 );
    pBodyGroups[nMaxGroups] = 0;

    for ( int iGroup = 0; iGroup < nMaxGroups; ++iGroup )
    {
        int iValue = pAnimating->GetBodygroup( iGroup );

        if ( iValue >= 0 && iValue <= 9 )
        {
            pBodyGroups[iGroup] = '0' + iValue;
        }
        else if ( iValue >= 10 && iValue <= 35 )
        {
            pBodyGroups[iGroup] = 'a' + iValue - 10;
        }
        else
        {
            pBodyGroups[iGroup] = '0';
        }
    }

    lua_pushstring( L, pBodyGroups );

    return 1;
}
LUA_BINDING_END( "string", "The bodygroup values as a string of hexadecimal values" )

// HL2SB (2026-10-16) GMod compat: the tolerant variant of the GMod contract,
// proven against the reference binaries: when the self is not an animating
// entity or its studio model is not loaded, GetBodyGroups answers an EMPTY
// TABLE (client.dll 0x180112D40 and server.dll 0x18018D2C0/FUN_18018CFA0 both
// build the empty table on that path), never an error and never nil.  The C
// menu's bodygroups filter (lua/autorun/properties/bodygroups.lua:19) runs on
// worldspawn whenever the player right-clicks the map, and duplicator.lua:187
// relies on the same contract: with the old strict luaL_checkanimating the
// whole property menu build aborted here with "calling 'GetBodyGroups' on bad
// self (CBaseAnimating expected, got NULL entity)".
LUA_BINDING_BEGIN( CBaseAnimating, GetBodyGroups, "class", "Get the bodygroup values as a table" )
{
    lua_CBaseAnimating *pAnimating = HL2SB_AnimatingArg( L, 1 );

    if ( pAnimating == NULL )
    {
        lua_newtable( L );
        return 1;
    }

    CStudioHdr *pstudiohdr = pAnimating->GetModelPtr();

    if ( !pstudiohdr )
    {
        lua_newtable( L );
        return 1;
    }

    int nMaxGroups = pAnimating->GetNumBodyGroups();

    lua_newtable( L );

    for ( int iGroup = 0; iGroup < nMaxGroups; ++iGroup )
    {
        // TODO: Make a nice push struct function for this
        lua_newtable( L );

        lua_pushinteger( L, iGroup );
        lua_setfield( L, -2, "id" );

        lua_pushstring( L, pAnimating->GetBodygroupName( iGroup ) );
        lua_setfield( L, -2, "name" );

        int subGroupCount = pAnimating->GetBodygroupCount( iGroup );
        lua_pushinteger( L, subGroupCount );
        lua_setfield( L, -2, "num" );

        // zero indexed table of names in the smd mesh file indicating what valid subgroup values are
        lua_newtable( L );

        mstudiobodyparts_t *pbodypart = pstudiohdr->pBodypart( iGroup );

        for ( int iSubGroup = 0; iSubGroup < subGroupCount; ++iSubGroup )
        {
            mstudiomodel_t *submodel = pbodypart->pModel( iSubGroup );
            lua_pushstring( L, submodel->pszName() );
            lua_rawseti( L, -2, iSubGroup );
        }

        lua_setfield( L, -2, "submodels" );

        // Bodygroup IDs and submodel keys are zero based, but the bodygroup
        // records are a Lua sequence. ARC9 iterates this list from 1 to #list.
        lua_rawseti( L, -2, iGroup + 1 );
    }

    return 1;
}
LUA_BINDING_END( "table", "The bodygroup values" )

LUA_BINDING_BEGIN( CBaseAnimating, SetSkin, "class", "Set the skin of the entity" )
{
    extern int HL2SB_EntitySetSkin( lua_State *L );
    return HL2SB_EntitySetSkin( L );
}
LUA_BINDING_END()

// HL2SB: GMod's Entity:SkinCount (https://wiki.facepunch.com/gmod/Entity:SkinCount).
// The skin slider of the player model editor builds itself from it
// (garrysmod/gamemodes/sandbox/gamemode/editor_player.lua:205: mdl.Entity:SkinCount()),
// HL2SB (2026-10-16) GMod compat: tolerant self, like the family above.
// GMod's SkinCount (client.dll 0x180128B60) returns NO values when the self is
// not an animating entity (the reference's lua/usermessages consumers read
// that as nil), and pushes 0 when the animating entity has no usable studio
// model (the 0x180128CAF exit is lua_pushnumber(0)); "model usable" is what
// the reference tests before reading numskinfamilies at studiohdr+0xE0.
LUA_BINDING_BEGIN( CBaseAnimating, SkinCount, "class", "Returns the amount of skins the entity has" )
{
    lua_CBaseAnimating *pAnimating = HL2SB_AnimatingArg( L, 1 );

    if ( pAnimating == NULL )
        return 0;

    CStudioHdr *pStudioHdr = pAnimating->GetModelPtr();

    lua_pushinteger( L, ( pStudioHdr != NULL ) ? pStudioHdr->numskinfamilies() : 0 );

    return 1;
}
LUA_BINDING_END( "number", "The amount of skins the entity's model has" )

// HL2SB: the per-group bodygroup readers used to live in the client-side
// binding file only (game/client/lua/lc_baseanimating.cpp), so GMod code
// running on the server (gamemode SetModel hooks, duplicator, sandbox menus)
// saw GetBodygroup / GetNumBodyGroups / GetBodygroupCount / GetBodygroupName /
// FindBodygroupByName as nil.  GMod registers all of them on BOTH realms
// (server.dll and client.dll both carry the methods), so they live here where
// the registration feeds both metatables.
LUA_BINDING_BEGIN( CBaseAnimating, GetBodygroup, "class", "Get the entity's bodygroup value for the given bodygroup id" )
{
    // HL2SB (2026-10-16) GMod compat: tolerant self, like the family above.
    // GMod's GetBodygroup (client.dll 0x180112FA0, server.dll 0x18018D520)
    // returns NO values for a non-animating self; the engine call itself is
    // null-model safe (game/shared/animation.cpp: GetBodygroup returns 0).
    lua_CBaseAnimating *pAnimating = HL2SB_AnimatingArg( L, 1 );

    if ( pAnimating == NULL )
        return 0;

    int iGroup = LUA_BINDING_ARGUMENT( luaL_checkint, 2, "bodygroup" );

    lua_pushinteger( L, pAnimating->GetBodygroup( iGroup ) );

    return 1;
}
LUA_BINDING_END( "integer", "The bodygroup value" )

// HL2SB (2026-10-16) GMod compat: tolerant self, like the family above.
// GMod's GetNumBodyGroups (client.dll 0x1801199B0, server.dll 0x180193E90)
// pushes 0 for a non-animating self.
LUA_BINDING_BEGIN( CBaseAnimating, GetNumBodyGroups, "class", "Returns the number of bodygroups on the entity's model" )
{
    lua_CBaseAnimating *pAnimating = HL2SB_AnimatingArg( L, 1 );

    lua_pushinteger( L, ( pAnimating != NULL ) ? pAnimating->GetNumBodyGroups() : 0 );

    return 1;
}
LUA_BINDING_END( "integer", "The number of bodygroups" )

// HL2SB (2026-10-16) GMod compat: tolerant self, like the family above.
// GMod's GetBodygroupCount (client.dll 0x180112D70) pushes 0 for a
// non-animating self.
LUA_BINDING_BEGIN( CBaseAnimating, GetBodygroupCount, "class", "Returns how many values the given bodygroup of the entity's model has" )
{
    lua_CBaseAnimating *pAnimating = HL2SB_AnimatingArg( L, 1 );

    if ( pAnimating == NULL )
    {
        lua_pushinteger( L, 0 );
        return 1;
    }

    int iGroup = LUA_BINDING_ARGUMENT( luaL_checkint, 2, "bodygroup" );

    lua_pushinteger( L, pAnimating->GetBodygroupCount( iGroup ) );

    return 1;
}
LUA_BINDING_END( "integer", "The number of values the bodygroup has" )

// HL2SB (2026-10-16) GMod compat: tolerant self, like the family above.
// GMod's GetBodygroupName (client.dll 0x180112E90) returns NO values for a
// non-animating self; an animating entity without a model answers "" (the
// engine's ::GetBodygroupName null path).
LUA_BINDING_BEGIN( CBaseAnimating, GetBodygroupName, "class", "Returns the name of the given bodygroup of the entity's model" )
{
    lua_CBaseAnimating *pAnimating = HL2SB_AnimatingArg( L, 1 );

    if ( pAnimating == NULL )
        return 0;

    int iGroup = LUA_BINDING_ARGUMENT( luaL_checkint, 2, "bodygroup" );

    lua_pushstring( L, pAnimating->GetBodygroupName( iGroup ) );

    return 1;
}
LUA_BINDING_END( "string", "The name of the bodygroup" )

// HL2SB (2026-10-16) GMod compat: tolerant self, like the family above.
// GMod's FindBodygroupByName (client.dll 0x180111520) returns NO values for a
// non-animating self; an animating entity without a model answers -1 (the
// engine's ::FindBodygroupByName null path).
LUA_BINDING_BEGIN( CBaseAnimating, FindBodygroupByName, "class", "Returns the bodygroup id with the given name on the entity's model" )
{
    lua_CBaseAnimating *pAnimating = HL2SB_AnimatingArg( L, 1 );

    if ( pAnimating == NULL )
        return 0;

    const char *pName = LUA_BINDING_ARGUMENT( luaL_checkstring, 2, "name" );

    lua_pushinteger( L, pAnimating->FindBodygroupByName( pName ) );

    return 1;
}
LUA_BINDING_END( "integer", "The bodygroup id" )

// HL2SB (2026-10-16) GMod compat: Entity:GetBoneParent( bone ) -- the studio
// bone's parent index, -1 when there is no parent or the bone is out of
// range.  The bone-manipulation widget walks parents to accumulate inherited
// scales and drags from this value
// (lua/autorun/properties/bone_manipulate.lua:166/242/226); those widget
// methods run in BOTH realms, and the property menu's server Receive chain
// re-runs the same file, so the method must exist on both metatables.
// Reference behavior (GMod win64): client.dll 0x1801138C0 and server.dll
// 0x18018DDC0 are the same shape -- a non-animating self or an out-of-range
// bone answers -1, never an error.  This used to live client-side only.
LUA_BINDING_BEGIN( CBaseAnimating, GetBoneParent, "class", "Get the parent bone index of the given bone" )
{
    lua_CBaseAnimating *pAnimating = HL2SB_AnimatingArg( L, 1 );

    if ( pAnimating == NULL )
    {
        lua_pushinteger( L, -1 );
        return 1;
    }

    int nBone = LUA_BINDING_ARGUMENT( luaL_checkint, 2, "bone" );

    CStudioHdr *pStudioHdr = pAnimating->GetModelPtr();

    if ( pStudioHdr == NULL || nBone < 0 || nBone >= pStudioHdr->numbones() )
    {
        lua_pushinteger( L, -1 );
        return 1;
    }

    lua_pushinteger( L, pStudioHdr->pBone( nBone )->parent );

    return 1;
}
LUA_BINDING_END( "integer", "The parent bone index, -1 for a root bone" )

// HL2SB (2026-10-16) GMod compat: Entity:BoneHasFlag( bone, flag ) -- whether
// the studio bone carries the given BONE_USED_BY_* flag.  The bone-manipulation
// widget filters the drawable bones with it
// (lua/entities/widget_bones.lua:154 `if ( !ent:BoneHasFlag( k,
// BONE_USED_BY_VERTEX_LOD0 ) ) then continue end`), and that widget's Setup
// runs from the property's server Receive chain, so the method must exist on
// both metatables.
// Reference behavior (GMod win64 client.dll 0x18010FD20 / server.dll
// 0x18018A200): a non-animating self or an out-of-range bone returns NO values;
// otherwise it pushes (boneflags[ bone ] & flag) != 0.
LUA_BINDING_BEGIN( CBaseAnimating, BoneHasFlag, "class", "Returns whether the given bone has the given flag set" )
{
    lua_CBaseAnimating *pAnimating = HL2SB_AnimatingArg( L, 1 );

    if ( pAnimating == NULL )
        return 0;

    int nBone = LUA_BINDING_ARGUMENT( luaL_checkint, 2, "bone" );

    CStudioHdr *pStudioHdr = pAnimating->GetModelPtr();

    if ( pStudioHdr == NULL || nBone < 0 || nBone >= pStudioHdr->numbones() )
        return 0;

    int nFlag = LUA_BINDING_ARGUMENT( luaL_checkint, 3, "flag" );

    lua_pushboolean( L, ( pStudioHdr->boneFlags( nBone ) & nFlag ) != 0 );

    return 1;
}
LUA_BINDING_END( "boolean", "Whether the bone has the flag" )

// HL2SB (2026-10-16) GMod compat: Entity:BoneLength( bone ) -- the distance
// between the bone and its parent bone.  The bone-manipulation widget sizes
// every bone button from it (lua/entities/widget_bones.lua:100/166), same
// widget chain as above.
// Reference behavior (GMod win64 client.dll 0x1801100E0 / server.dll
// 0x18018A5D0): a non-animating self or an out-of-range bone returns NO
// values; a bone with no parent (parent < 1) answers 0; otherwise the
// distance between the two bone positions, computed through the same
// GetBonePosition the GetBonePosition binding uses.
LUA_BINDING_BEGIN( CBaseAnimating, BoneLength, "class", "Returns the length of the bone (distance between the bone and its parent)" )
{
    lua_CBaseAnimating *pAnimating = HL2SB_AnimatingArg( L, 1 );

    if ( pAnimating == NULL )
        return 0;

    int nBone = LUA_BINDING_ARGUMENT( luaL_checkint, 2, "bone" );

    CStudioHdr *pStudioHdr = pAnimating->GetModelPtr();

    if ( pStudioHdr == NULL || nBone < 0 || nBone >= pStudioHdr->numbones() )
        return 0;

    const int nParent = pStudioHdr->pBone( nBone )->parent;

    if ( nParent < 1 )
    {
        lua_pushinteger( L, 0 );
        return 1;
    }

    Vector vecBonePos, vecParentPos;
    QAngle angDummy;
    pAnimating->GetBonePosition( nBone, vecBonePos, angDummy );
    pAnimating->GetBonePosition( nParent, vecParentPos, angDummy );

    lua_pushnumber( L, ( vecParentPos - vecBonePos ).Length() );

    return 1;
}
LUA_BINDING_END( "number", "The length of the bone" )

LUA_BINDING_BEGIN( CBaseAnimating, GetFlexBounds, "class", "Returns the min and max values for the target flex controller" )
{
    lua_CBaseEntity *pEntity = LUA_BINDING_ARGUMENT( luaL_checkentity, 1, "entity" );
    lua_CBaseAnimating *pAnimating = !pEntity->IsMarkedForDeletion() ? pEntity->GetBaseAnimating() : NULL;
    CStudioHdr *pStudioHdr = pAnimating ? pAnimating->GetModelPtr() : NULL;
    if ( !pStudioHdr )
        return 0;

    const double index = LUA_BINDING_ARGUMENT( lua_tonumber, 2, "flexControllerIndex" );
    if ( !( index > -1.0 && index < pStudioHdr->numflexcontrollers() ) )
        return 0;
    const mstudioflexcontroller_t *flex = pStudioHdr->pFlexcontroller( ( LocalFlexController_t )( int )index );
    lua_pushnumber( L, flex->min );
    lua_pushnumber( L, flex->max );

    return 2;
}
LUA_BINDING_END( "number", "The min value", "number", "The max value" )

LUA_BINDING_BEGIN( CBaseAnimating, GetFlexCount, "class", "Get the number of flex controllers" )
{
    lua_CBaseAnimating *pAnimating = LUA_BINDING_ARGUMENT( luaL_checkanimating, 1, "entity" );

    lua_pushinteger( L, pAnimating->GetNumFlexControllers() );

    return 1;
}
LUA_BINDING_END( "integer", "The number of flex controllers" )

LUA_BINDING_BEGIN( CBaseAnimating, GetFlexName, "class", "Get the flex controller name by the flex controller index" )
{
    lua_CBaseAnimating *pAnimating = HL2SB_AnimatingArg( L, 1 );
    const double index = LUA_BINDING_ARGUMENT( luaL_checknumber, 2, "flexControllerIndex" );
    CStudioHdr *header = pAnimating ? pAnimating->GetModelPtr() : NULL;
    if ( !header || !( index >= 0 && index < header->numflexcontrollers() ) )
        return 0;

    lua_pushstring( L, pAnimating->GetFlexControllerName( ( LocalFlexController_t )( int )index ) );

    return 1;
}
LUA_BINDING_END( "string", "The flex controller name" )





LUA_BINDING_BEGIN( CBaseAnimating, GetMaterials, "class", "Get the materials" )
{
    extern int HL2SB_EntityGetMaterials( lua_State *L );
    return HL2SB_EntityGetMaterials( L );
}
LUA_BINDING_END( "table", "The materials" )

LUA_BINDING_BEGIN( CBaseAnimating, GetSubModels, "class", "Get the submodels" )
{
    lua_CBaseEntity *pEntity = luaL_checkentity( L, 1 );
    const model_t *pModel = pEntity->GetModel();
    const studiohdr_t *pRenderHdr = pModel && modelinfo ? modelinfo->GetStudiomodel( pModel ) : NULL;
    if ( !pRenderHdr )
        return 0;

    lua_newtable( L );

    for ( int i = 0; i < pRenderHdr->numincludemodels; i++ )
    {
        const mstudiomodelgroup_t *pGroup = pRenderHdr->pModelGroup( i );
        lua_newtable( L );

        lua_pushstring( L, pGroup->pszName() );
        lua_setfield( L, -2, "name" );

        lua_pushinteger( L, i );
        lua_setfield( L, -2, "id" );

        lua_rawseti( L, -2, i + 1 );  // 1 indexed
    }

    return 1;
}
LUA_BINDING_END( "table", "The submodels" )

LUA_BINDING_BEGIN( CBaseAnimating, GetSequences, "class", "Get all sequences the model has." )
{
    lua_CBaseAnimating *pAnimating = LUA_BINDING_ARGUMENT( luaL_checkanimating, 1, "entity" );

    CStudioHdr *pStudioHdr = pAnimating->GetModelPtr();

    if ( !pStudioHdr )
    {
        DevWarning( "CBaseAnimating::GetSequences failed: no model\n" );
        lua_newtable( L );
        return 1;
    }

    lua_newtable( L );

    for ( int i = 0; i < pStudioHdr->GetNumSeq(); i++ )
    {
        mstudioseqdesc_t &seqdesc = pStudioHdr->pSeqdesc( i );

        lua_pushnumber( L, i + 1 );  // 1 indexed
        lua_pushstring( L, seqdesc.pszLabel() );
        lua_settable( L, -3 );
    }

    return 1;
}
LUA_BINDING_END( "table", "The sequences" )


LUA_BINDING_BEGIN( CBaseAnimating, GetRagdollOwner, "class", "Gets the entity a client ragdoll came from." )
{
    lua_CBaseEntity *pEntity = luaL_checkentity( L, 1 );
    lua_CBaseEntity *pOwner = NULL;
#ifdef CLIENT_DLL
    if ( pEntity && !pEntity->IsMarkedForDeletion() )
    {
        C_ClientRagdoll *pRagdoll = dynamic_cast<C_ClientRagdoll *>( pEntity );
        if ( pRagdoll )
            pOwner = pRagdoll->OPGM_GetRagdollSource();
#if defined( HL2MP )
        else
        {
            C_HL2MPRagdoll *pPlayerRagdoll = dynamic_cast<C_HL2MPRagdoll *>( pEntity );
            if ( pPlayerRagdoll )
                pOwner = pPlayerRagdoll->OPGM_GetRagdollSource();
        }
#endif
    }
    if ( pOwner && pOwner->IsMarkedForDeletion() )
        pOwner = NULL;
#else
    // The reference server method returns NULL, even for a valid entity.
    (void)pEntity;
#endif
    lua_pushentity( L, pOwner );
    return 1;
}
LUA_BINDING_END( "Entity", "Ragdoll source or NULL" )

LUA_BINDING_BEGIN( CBaseAnimating, ViewModelIndex, "class", "Gets the index of a player viewmodel." )
{
    lua_CBaseEntity *pEntity = luaL_checkentity( L, 1 );
    CBaseViewModel *pViewModel = pEntity && !pEntity->IsMarkedForDeletion() ?
        dynamic_cast<CBaseViewModel *>( pEntity ) : NULL;
    if ( !pViewModel )
        return 0;
    lua_pushnumber( L, pViewModel->ViewModelIndex() );
    return 1;
}
LUA_BINDING_END( "number", "Viewmodel index" )

static CBaseCombatWeapon *OPGM_GetActiveEntityWeapon( lua_State *L )
{
    lua_CBaseEntity *pEntity = luaL_checkentity( L, 1 );
    auto *pCharacter = pEntity && !pEntity->IsMarkedForDeletion() ?
        pEntity->MyCombatCharacterPointer() : NULL;
    CBaseCombatWeapon *pWeapon = pCharacter ? pCharacter->GetActiveWeapon() : NULL;
    return pWeapon && !pWeapon->IsMarkedForDeletion() ? pWeapon : NULL;
}

LUA_BINDING_BEGIN( CBaseAnimating, Weapon_SetActivity, "class", "Sets the activity of the entity's active weapon." )
{
    CBaseCombatWeapon *pWeapon = OPGM_GetActiveEntityWeapon( L );
    if ( !pWeapon )
        return 0;
    const double activity = luaL_checknumber( L, 2 );
    const double duration = luaL_checknumber( L, 3 );
    if ( activity >= INT_MIN && activity <= INT_MAX &&
         duration >= -FLT_MAX && duration <= FLT_MAX )
        pWeapon->SetActivity( (Activity)(int)activity, (float)duration );
    return 0;
}
LUA_BINDING_END( "", "" )

LUA_BINDING_BEGIN( CBaseAnimating, Weapon_TranslateActivity, "class", "Translates an activity through the active weapon." )
{
    CBaseCombatWeapon *pWeapon = OPGM_GetActiveEntityWeapon( L );
    if ( !pWeapon )
        return 0;
    const double activity = luaL_checknumber( L, 2 );
    if ( !( activity >= INT_MIN && activity <= INT_MAX ) )
        return luaL_argerror( L, 2, "activity out of range" );
    lua_pushnumber( L, pWeapon->ActivityOverride( (Activity)(int)activity, NULL ) );
    return 1;
}
LUA_BINDING_END( "number", "Translated activity" )

#ifdef CLIENT_DLL
LUA_BINDING_BEGIN( CBaseAnimating, SetupPhonemeMappings, "class", "Sets a flex entity's phoneme file prefix." )
{
    lua_CBaseEntity *pEntity = luaL_checkentity( L, 1 );
    C_BaseFlex *pFlex = pEntity && !pEntity->IsMarkedForDeletion() ?
        dynamic_cast<C_BaseFlex *>( pEntity ) : NULL;
    if ( !pFlex )
        return 0;
    size_t length = 0;
    const char *pRoot = luaL_checklstring( L, 2, &length );
    if ( length != Q_strlen( pRoot ) || pRoot[0] == '/' || pRoot[0] == '\\' ||
         Q_strstr( pRoot, ".." ) || strchr( pRoot, ':' ) )
        return luaL_argerror( L, 2, "expected a phoneme prefix relative to expressions/" );
    pFlex->SetupMappings( pRoot );
    return 0;
}
LUA_BINDING_END( "", "" )
#endif

static lua_CBaseAnimating *OPGM_GetStudioEntity( lua_State *L )
{
    lua_CBaseEntity *pEntity = luaL_checkentity( L, 1 );
    return pEntity && !pEntity->IsMarkedForDeletion() ? pEntity->GetBaseAnimating() : NULL;
}

LUA_BINDING_BEGIN( CBaseAnimating, GetAnimCount, "class", "Gets the number of animation descriptors." )
{
    lua_CBaseAnimating *pAnimating = OPGM_GetStudioEntity( L );
    CStudioHdr *pHdr = pAnimating ? pAnimating->GetModelPtr() : NULL;
    if ( !pHdr || !pHdr->IsValid() )
        return 0;
    const virtualmodel_t *pVirtual = pHdr->GetVirtualModel();
    lua_pushnumber( L, pVirtual ? pVirtual->m_anim.Count() : pHdr->GetRenderHdr()->numlocalanim );
    return 1;
}
LUA_BINDING_END( "number", "Animation count" )

static const mstudiobone_t *OPGM_GetStudioBone( lua_State *L )
{
    lua_CBaseAnimating *pAnimating = OPGM_GetStudioEntity( L );
    CStudioHdr *pHdr = pAnimating ? pAnimating->GetModelPtr() : NULL;
    if ( !pHdr || !pHdr->IsValid() )
        return NULL;
    const double index = luaL_checknumber( L, 2 );
    return index > -1 && index < pHdr->numbones() ? pHdr->pBone( (int)index ) : NULL;
}

LUA_BINDING_BEGIN( CBaseAnimating, GetBoneContents, "class", "Gets the contents flags for a bone." )
{
    const mstudiobone_t *pBone = OPGM_GetStudioBone( L );
    lua_pushnumber( L, pBone ? pBone->contents : 0 );
    return 1;
}
LUA_BINDING_END( "number", "Bone contents flags" )

LUA_BINDING_BEGIN( CBaseAnimating, GetBoneSurfaceProp, "class", "Gets the surface property of a bone." )
{
    const mstudiobone_t *pBone = OPGM_GetStudioBone( L );
    if ( pBone )
        lua_pushstring( L, pBone->pszSurfaceProp() );
    else
        lua_pushnumber( L, 0 );
    return 1;
}
LUA_BINDING_END( "string or number", "Bone surface name or zero" )

LUA_BINDING_BEGIN( CBaseAnimating, GetBoneController, "class", "Gets a bone controller value." )
{
    lua_CBaseAnimating *pAnimating = OPGM_GetStudioEntity( L );
    if ( !pAnimating )
        return 0;
    const double index = luaL_checknumber( L, 2 );
    if ( !( index > -1 && index < lua_CBaseAnimating::NUM_BONECTRLS ) )
    {
        lua_pushnumber( L, 0 );
        return 1;
    }
#ifdef CLIENT_DLL
    lua_pushnumber( L, pAnimating->OPGM_GetEncodedBoneController( (int)index ) );
#else
    CStudioHdr *pHdr = pAnimating->GetModelPtr();
    lua_pushnumber( L, pHdr && pHdr->IsValid() ? pAnimating->GetBoneController( (int)index ) : 0 );
#endif
    return 1;
}
LUA_BINDING_END( "number", "Controller value" )

LUA_BINDING_BEGIN( CBaseAnimating, SetBoneController, "class", "Sets a bone controller value." )
{
    lua_CBaseAnimating *pAnimating = OPGM_GetStudioEntity( L );
    if ( !pAnimating )
        return 0;
    const float value = luaL_checknumber( L, 3 );
    const double index = luaL_checknumber( L, 2 );
    CStudioHdr *pHdr = pAnimating->GetModelPtr();
    if ( pHdr && pHdr->IsValid() && index > -1 && index < lua_CBaseAnimating::NUM_BONECTRLS )
        pAnimating->SetBoneController( (int)index, value );
    return 0;
}
LUA_BINDING_END( "", "" )

LUA_BINDING_BEGIN( CBaseAnimating, GetHitBoxGroupCount, "class", "Gets the model hitbox-set count." )
{
    lua_CBaseAnimating *pAnimating = OPGM_GetStudioEntity( L );
    CStudioHdr *pHdr = pAnimating ? pAnimating->GetModelPtr() : NULL;
    lua_pushnumber( L, pHdr && pHdr->IsValid() ? pHdr->numhitboxsets() : 0 );
    return 1;
}
LUA_BINDING_END( "number", "Hitbox-set count" )

LUA_BINDING_BEGIN( CBaseAnimating, GetHitBoxHitGroup, "class", "Gets a hitbox's damage group." )
{
    int box;
    mstudiohitboxset_t *pSet = LuaHitBoxSet( L, &box );
    if ( !pSet )
        return 0;
    lua_pushnumber( L, pSet->pHitbox( box )->group );
    return 1;
}
LUA_BINDING_END( "number", "Hit group" )

static CStudioHdr *OPGM_GetStudioSequence( lua_State *L, lua_CBaseAnimating *pAnimating, int &iSequence )
{
    const double index = luaL_checknumber( L, 2 );
    CStudioHdr *pHdr = pAnimating ? pAnimating->GetModelPtr() : NULL;
    if ( !pHdr || !pHdr->IsValid() || !pHdr->SequencesAvailable() || !( index > -1 && index < pHdr->GetNumSeq() ) )
        return NULL;
    iSequence = (int)index;
    return pHdr;
}

static const float *OPGM_GetStudioPose( lua_CBaseAnimating *pAnimating, CStudioHdr *pHdr, float *pPose )
{
#ifdef CLIENT_DLL
    pAnimating->GetPoseParameters( pHdr, pPose );
    return pPose;
#else
    return pAnimating->GetPoseParameterArray();
#endif
}

LUA_BINDING_BEGIN( CBaseAnimating, GetSequenceMovement, "class", "Gets root motion between two sequence cycles." )
{
    lua_CBaseAnimating *pAnimating = OPGM_GetStudioEntity( L );
    if ( !pAnimating )
        return 0;

    int iSequence;
    CStudioHdr *pHdr = OPGM_GetStudioSequence( L, pAnimating, iSequence );
    const double from = luaL_optnumber( L, 3, 0 );
    const double to = luaL_optnumber( L, 4, 1 );
    float pose[MAXSTUDIOPOSEPARAM];
    Vector movement;
    QAngle rotation;
    // Native animation movement factors whole cycles through an integer.
    const bool bMoved = pHdr && from > -2147483647.0 && from < 2147483520.0 &&
        to > -2147483647.0 && to < 2147483520.0 &&
        Studio_SeqMovement( pHdr, iSequence, (float)from, (float)to,
            OPGM_GetStudioPose( pAnimating, pHdr, pose ), movement, rotation );
    lua_pushboolean( L, bMoved );
    if ( !bMoved )
        return 1;
    lua_pushvector( L, movement );
    lua_pushangle( L, rotation );
    return 3;
}
LUA_BINDING_END( "boolean, Vector, Angle", "Whether movement was found and its displacement and rotation" )

LUA_BINDING_BEGIN( CBaseAnimating, GetSequenceVelocity, "class", "Gets root-motion velocity at a sequence cycle." )
{
    lua_CBaseAnimating *pAnimating = OPGM_GetStudioEntity( L );
    Vector velocity( 0, 0, 0 );
    if ( pAnimating )
    {
        int iSequence;
        CStudioHdr *pHdr = OPGM_GetStudioSequence( L, pAnimating, iSequence );
        const double cycle = luaL_checknumber( L, 3 );
        if ( pHdr && cycle > -2147483647.0 && cycle < 2147483520.0 )
        {
            float pose[MAXSTUDIOPOSEPARAM];
            Studio_SeqVelocity( pHdr, iSequence, (float)cycle,
                OPGM_GetStudioPose( pAnimating, pHdr, pose ), velocity );
        }
    }
    lua_pushvector( L, velocity );
    return 1;
}
LUA_BINDING_END( "Vector", "Sequence velocity" )

LUA_BINDING_BEGIN( CBaseAnimating, GetModelContents, "class", "Gets the model contents flags." )
{
    lua_CBaseEntity *pEntity = luaL_checkentity( L, 1 );
    const int contents = modelinfo && pEntity && !pEntity->IsMarkedForDeletion() && pEntity->GetModel() ?
        modelinfo->GetModelContents( pEntity->GetModelIndex() ) : 0;
    lua_pushnumber( L, contents );
    return 1;
}
LUA_BINDING_END( "number", "Model contents flags" )

LUA_BINDING_BEGIN( CBaseAnimating, SelectWeightedSequenceSeeded, "class", "Selects a weighted activity sequence using an explicit seed." )
{
    lua_CBaseAnimating *pAnimating = OPGM_GetStudioEntity( L );
    if ( !pAnimating )
        return 0;

    const double activity = luaL_checknumber( L, 2 );
    const double seed = luaL_checknumber( L, 3 );
    if ( !( activity >= 0 && activity <= INT_MAX ) )
        return luaL_argerror( L, 2, "invalid activity" );
    if ( !( seed > INT_MIN && seed <= INT_MAX ) )
        return luaL_argerror( L, 3, "seed out of range" );

    CStudioHdr *pHdr = pAnimating->GetModelPtr();
    int sequence = -1;
    if ( pHdr && pHdr->IsValid() && pHdr->SequencesAvailable() )
    {
        const int iActivity = (int)activity;
        const int current = pAnimating->GetSequence();
        const int count = pHdr->GetNumSeq();
        int64 total = 0;
        for ( int i = 0; i < count; ++i )
        {
            int weight = 0;
            if ( ::GetSequenceActivity( pHdr, i, &weight ) != iActivity )
                continue;
            if ( i == current && weight < 0 )
            {
                sequence = i;
                break;
            }
            total += weight < 0 ? -(int64)weight : weight;
        }

        if ( sequence < 0 && total > 0 && total <= INT_MAX )
        {
            // Match the native weighted order without reseeding the shared random stream.
            CUniformRandomStream random;
            random.SetSeed( (int)seed );
            int64 slot = random.RandomInt( 0, (int)total - 1 );
            for ( int i = 0; i < count; ++i )
            {
                int weight = 0;
                if ( ::GetSequenceActivity( pHdr, i, &weight ) != iActivity )
                    continue;
                slot -= weight < 0 ? -(int64)weight : weight;
                if ( slot < 0 )
                {
                    sequence = i;
                    break;
                }
            }
        }
    }
    lua_pushnumber( L, sequence );
    return 1;
}
LUA_BINDING_END( "number", "Sequence index or -1" )

LUA_BINDING_BEGIN( CBaseAnimating, IsValidLayer, "class", "Checks whether an animation layer is active." )
{
    CBaseAnimatingOverlay *pOverlay = CheckLuaAnimationOverlay( L );
    const int layer = GetLuaAnimationLayerIndex( L );
    lua_pushboolean( L, GetLuaAnimationLayer( pOverlay, layer ) != NULL );
    return 1;
}
LUA_BINDING_END( "boolean", "Whether the layer is active" )

#ifndef CLIENT_DLL
LUA_BINDING_BEGIN( CBaseAnimating, GetSequenceMoveYaw, "class", "Gets yaw rotation over the sequence." )
{
    lua_CBaseAnimating *pAnimating = OPGM_GetStudioEntity( L );
    int iSequence;
    CStudioHdr *pHdr = OPGM_GetStudioSequence( L, pAnimating, iSequence );
    lua_pushnumber( L, pHdr ? pAnimating->GetSequenceMoveYaw( iSequence ) : 0 );
    return 1;
}
LUA_BINDING_END( "number", "Sequence movement yaw" )

LUA_BINDING_BEGIN( CBaseAnimating, AddLayeredSequence, "class", "Starts a sequence in an animation layer." )
{
    CBaseAnimatingOverlay *pOverlay = CheckLuaAnimationOverlay( L );
    if ( !pOverlay )
        return 0;
    int iSequence;
    CStudioHdr *pHdr = OPGM_GetStudioSequence( L, pOverlay, iSequence );
    const double priority = luaL_checknumber( L, 3 );
    lua_pushnumber( L, pHdr && priority >= INT_MIN && priority <= INT_MAX ?
        pOverlay->AddLayeredSequence( iSequence, (int)priority ) : -1 );
    return 1;
}
LUA_BINDING_END( "number", "Layer index" )

LUA_BINDING_BEGIN( CBaseAnimating, FindGestureLayer, "class", "Finds a gesture layer by activity." )
{
    CBaseAnimatingOverlay *pOverlay = CheckLuaAnimationOverlay( L );
    if ( !pOverlay )
        return 0;
    const double activity = luaL_checknumber( L, 2 );
    lua_pushnumber( L, activity >= INT_MIN && activity <= INT_MAX ?
        pOverlay->FindGestureLayer( (Activity)(int)activity ) : -1 );
    return 1;
}
LUA_BINDING_END( "number", "Layer index or -1" )

LUA_BINDING_BEGIN( CBaseAnimating, FindGestureSequenceLayer, "class", "Finds a gesture layer by sequence." )
{
    CBaseAnimatingOverlay *pOverlay = CheckLuaAnimationOverlay( L );
    if ( !pOverlay )
        return 0;
    int iSequence;
    if ( OPGM_GetStudioSequence( L, pOverlay, iSequence ) )
    {
        for ( int i = 0; i < pOverlay->GetNumAnimOverlays(); ++i )
        {
            CAnimationLayer *pLayer = pOverlay->IsValidLayer( i ) ? pOverlay->GetAnimOverlay( i ) : NULL;
            if ( pLayer && !pLayer->IsKillMe() && pLayer->m_nSequence == iSequence )
            {
                lua_pushnumber( L, i );
                return 1;
            }
        }
    }
    lua_pushnumber( L, -1 );
    return 1;
}
LUA_BINDING_END( "number", "Layer index or -1" )

LUA_BINDING_BEGIN( CBaseAnimating, RemoveLayer, "class", "Removes an animation layer." )
{
    CBaseAnimatingOverlay *pOverlay = CheckLuaAnimationOverlay( L );
    const double layer = luaL_checknumber( L, 2 );
    if ( GetLuaAnimationLayer( pOverlay, layer ) )
        pOverlay->RemoveLayer( (int)layer, 0.2f, 0.0f );
    return 0;
}
LUA_BINDING_END( "", "" )

LUA_BINDING_BEGIN( CBaseAnimating, SetLayerAutokill, "class", "Sets whether a finished layer is automatically removed." )
{
    CBaseAnimatingOverlay *pOverlay = CheckLuaAnimationOverlay( L );
    const double layer = luaL_checknumber( L, 2 );
    const bool bAutokill = lua_toboolean( L, 3 ) != 0;
    if ( GetLuaAnimationLayer( pOverlay, layer ) )
        pOverlay->SetLayerAutokill( (int)layer, bAutokill );
    return 0;
}
LUA_BINDING_END( "", "" )
#endif

/*
** Adds this file's bindings to the CBaseAnimating metatable that
** luaopen_CBaseAnimating already created (client and server each have their own
** implementation of that library, and both install the same metatable name).
*/
LUALIB_API int luaopen_CBaseAnimating_shared( lua_State *L )
{
    LUA_PUSH_METATABLE_TO_EXTEND( L, LUA_BASEANIMATINGLIBNAME );

    LUA_REGISTRATION_COMMIT( CBaseAnimating );

    return 1;
}
