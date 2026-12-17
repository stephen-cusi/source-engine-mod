//========== HL2SB - GMod compat ==========--
//
// Purpose: GMod's navmesh Lua surface - `navmesh.*`, `CNavArea:*` and `Path()`.
//
//   NextBot scripts navigate with two things:
//
//     navmesh.GetNearestNavArea / GetNavArea / Find / area:GetHidingSpots ...
//     Path( "Follow" ) : SetMinLookAheadDistance / SetGoalTolerance / Compute /
//                        IsValid / Update / Draw / GetAge / GetLength
//
//   base_nextbot's whole movement is the second one - MoveToPos() builds a
//   Path( "Follow" ), computes it toward the goal and then Update()s it every
//   frame - which is why SCP-096 cannot chase anything until this file exists.
//
//   Everything here is a thin binding over the nav mesh this fork already
//   compiles (game/server/nav_mesh.vpc, USE_NAV_MESH) and the NextBot path
//   follower from game/server/nextbot.vpc.  ⚠️ GMod uses the BASE nav mesh
//   (subversion 0, TheNavMesh) and so does nav_mesh.vpc; the CS:GO bot mesh
//   (CSNavMesh, subversion 1) is a different class and is not involved.
//
//   Deviations, all deliberate and documented at the point they happen:
//     * navmesh.Find() filters the areas inside the radius by the step up/down
//       the caller asked for, which is what the name means for base_nextbot's
//       FindSpots(); it is not the engine's own (editor-only) area search.
//===========================================================================//

#include "cbase.h"
#include "lnavmesh.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "lbaseentity_shared.h"
#include "mathlib/lvector.h"
#include "worldsize.h"

#include "nav_mesh.h"
#include "nav_area.h"
#include "nav_pathfind.h"
#include "NextBotInterface.h"
#include "Path/NextBotPathFollow.h"
#include "Path/NextBotChasePath.h"

// HL2SB: the NextBot movement diagnostics gate (defined in luanextbot.cpp).
extern ConVar hl2sb_nextbot_debug;

#include "tier0/memdbgon.h"

extern ConVar hl2sb_dev_msgs;

#ifdef LUA_SDK
extern unsigned int g_nOPGMNavMeshEpoch;
extern unsigned int g_nOPGMNavObjectRevision;
extern bool OPGM_IsLuaEntityPendingRemoval( CBaseEntity * );

static void PushNavArea( lua_State *, CNavArea * );
void OPGM_PushLuaNavLadder( lua_State *, const CNavLadder * );

struct OPGMLuaPathSearch
{
	lua_State *state;
	int generator;
	EHANDLE bot;
	EHANDLE subject;
	bool hasSubject;
	bool inCallback;
	bool aborted;
	bool luaError;
};

static OPGMLuaPathSearch *s_pOPGMLuaPathSearch = NULL;

bool OPGM_NavSearchInLuaCallback()
{
	return s_pOPGMLuaPathSearch && s_pOPGMLuaPathSearch->inCallback;
}

bool OPGM_NavSearchAborted()
{
	return s_pOPGMLuaPathSearch && s_pOPGMLuaPathSearch->aborted;
}

void OPGM_RejectLuaNavMutation( lua_State *L )
{
	if ( OPGM_NavSearchInLuaCallback() )
		luaL_error( L, "cannot change navigation state from a path cost generator" );
}

static bool OPGM_IsLivePathEntity( const EHANDLE &handle )
{
	CBaseEntity *pEntity = handle.Get();
	return pEntity && !pEntity->IsMarkedForDeletion() && !OPGM_IsLuaEntityPendingRemoval( pEntity );
}

//-----------------------------------------------------------------------------
// The cost functor the path builder needs.
//
// Path::Compute() is a template over a functor that answers "how expensive is
// it to move from fromArea into area" (game/server/NextBot/Path/NextBotPath.h:156
// and :273).  The engine's own bots hand it their own class (CSimpleBot uses
// CSimpleBotPathCost, simple_bot.h:45); this is the generic version, and it asks
// the BOT's locomotion the same questions GMod's pathing does - a bot that
// cannot traverse an area (too steep, wrong type) never gets a path through it.
//-----------------------------------------------------------------------------
class CLuaPathCost : public IPathCost
{
public:
	CLuaPathCost( INextBot *me, OPGMLuaPathSearch *pSearch = NULL )
		: m_me( me ), m_pSearch( pSearch )
	{
	}

	virtual float operator()( CNavArea *area, CNavArea *fromArea, const CNavLadder *ladder, const CFuncElevator *elevator, float length ) const
	{
		OPGMLuaPathSearch *pSearch = m_pSearch;
		if ( pSearch )
		{
			if ( pSearch->aborted )
				return -1.0f;

			lua_State *L = pSearch->state;
			const unsigned int nEpoch = g_nOPGMNavMeshEpoch;
			const unsigned int nRevision = g_nOPGMNavObjectRevision;
			const unsigned int nSearchMarker = CNavArea::OPGM_GetSearchMarker();

			lua_pushvalue( L, pSearch->generator );
			PushNavArea( L, area );
			PushNavArea( L, fromArea );
			OPGM_PushLuaNavLadder( L, ladder );
			// This engine branch has no concrete navigation elevator entity.
			lua_pushentity( L, NULL );
			lua_pushnumber( L, length );

			pSearch->inCallback = true;
			const int status = lua_pcall( L, 5, 1, 0 );
			pSearch->inCallback = false;
			if ( status )
			{
				pSearch->aborted = true;
				pSearch->luaError = true;
				return -1.0f;
			}

			const float flCost = lua_isnumber( L, -1 ) ? (float)lua_tonumber( L, -1 ) : -1.0f;
			lua_pop( L, 1 );
			pSearch->aborted = nEpoch != g_nOPGMNavMeshEpoch ||
				nRevision != g_nOPGMNavObjectRevision ||
				nSearchMarker != CNavArea::OPGM_GetSearchMarker() ||
				!OPGM_IsLivePathEntity( pSearch->bot ) ||
				( pSearch->hasSubject && !OPGM_IsLivePathEntity( pSearch->subject ) );
			return pSearch->aborted || !IsFinite( flCost ) ? -1.0f : flCost;
		}

		if ( fromArea == NULL )
		{
			// first area in the path: no cost
			return 0.0f;
		}

		ILocomotion *pMover = m_me ? m_me->GetLocomotionInterface() : NULL;

		if ( pMover && !pMover->IsAreaTraversable( area ) )
		{
			return -1.0f;				// our locomotor says we cannot move here
		}

		float dist;

		if ( ladder )
		{
			dist = ladder->m_length;
		}
		else if ( length > 0.0f )
		{
			dist = length;
		}
		else
		{
			dist = ( area->GetCenter() - fromArea->GetCenter() ).Length();
		}

		float cost = dist + fromArea->GetCostSoFar();

		if ( pMover )
		{
			const float deltaZ = fromArea->ComputeAdjacentConnectionHeightChange( area );

			if ( deltaZ >= pMover->GetStepHeight() )
			{
				if ( deltaZ >= pMover->GetMaxJumpHeight() )
				{
					return -1.0f;		// too high to reach
				}

				// jumping is slower than walking
				cost += 5.0f * dist;
			}
			else if ( deltaZ < -pMover->GetDeathDropHeight() )
			{
				return -1.0f;			// too far to drop
			}
		}

		return cost;
	}

	INextBot *m_me;
	OPGMLuaPathSearch *m_pSearch;
};

//-----------------------------------------------------------------------------
// CNavArea - the "CNavArea" userdata.
//-----------------------------------------------------------------------------
struct OPGMNavAreaHandle
{
	CNavArea *area;
	unsigned int id;
	unsigned int epoch;
};

static CNavArea *OPGM_ResolveNavArea( const OPGMNavAreaHandle *pHandle )
{
	if ( !pHandle || !pHandle->area || !TheNavMesh || pHandle->epoch != g_nOPGMNavMeshEpoch )
		return NULL;

	CNavArea *pArea = TheNavMesh->GetNavAreaByID( pHandle->id );
	return pArea == pHandle->area ? pArea : NULL;
}

static CNavArea *CheckNavArea( lua_State *L )
{
	const OPGMNavAreaHandle *pHandle = static_cast<const OPGMNavAreaHandle *>( luaL_checkudata( L, 1, "CNavArea" ) );
	return OPGM_ResolveNavArea( pHandle );
}

// The same, for an area handed in as an argument (nil is a legal answer).
static CNavArea *CheckNavAreaAt( lua_State *L, int nArg )
{
	if ( lua_isnoneornil( L, nArg ) )
		return NULL;

	const OPGMNavAreaHandle *pHandle = static_cast<const OPGMNavAreaHandle *>( luaL_testudata( L, nArg, "CNavArea" ) );
	return OPGM_ResolveNavArea( pHandle );
}

static void PushNavArea( lua_State *L, CNavArea *pArea )
{
	if ( pArea == NULL )
	{
		lua_pushnil( L );
		return;
	}

	OPGMNavAreaHandle *pHandle = static_cast<OPGMNavAreaHandle *>( lua_newuserdata( L, sizeof( OPGMNavAreaHandle ) ) );
	pHandle->area = pArea;
	pHandle->id = pArea->GetID();
	pHandle->epoch = g_nOPGMNavMeshEpoch;

	luaL_getmetatable( L, "CNavArea" );
	lua_setmetatable( L, -2 );
}

// HL2SB: exported so the NextBot metatable (lnpc_shared.cpp) can hand a bot's
// last known nav area to Lua through the same CNavArea userdata this module
// uses everywhere else.
void LuaPushNavArea( lua_State *L, CNavArea *pArea )
{
	PushNavArea( L, pArea );
}

CNavArea *OPGM_CheckLuaNavArea( lua_State *L, int nArg )
{
	const OPGMNavAreaHandle *pHandle = static_cast<const OPGMNavAreaHandle *>( luaL_checkudata( L, nArg, "CNavArea" ) );
	return OPGM_ResolveNavArea( pHandle );
}

struct OPGMNavLadderHandle
{
	const CNavLadder *ladder;
	unsigned int id;
	unsigned int epoch;
};

static CNavLadder *OPGM_ResolveNavLadder( const OPGMNavLadderHandle *pHandle )
{
	if ( !pHandle || !pHandle->ladder || !TheNavMesh || pHandle->epoch != g_nOPGMNavMeshEpoch )
		return NULL;

	CNavLadder *pLadder = TheNavMesh->GetLadderByID( pHandle->id );
	return pLadder == pHandle->ladder ? pLadder : NULL;
}

CNavLadder *OPGM_CheckLuaNavLadder( lua_State *L, int nArg )
{
	if ( lua_isnoneornil( L, nArg ) )
		return NULL;
	return OPGM_ResolveNavLadder( static_cast<const OPGMNavLadderHandle *>( luaL_checkudata( L, nArg, "CNavLadder" ) ) );
}

void OPGM_PushLuaNavLadder( lua_State *L, const CNavLadder *pLadder )
{
	if ( !pLadder || !TheNavMesh || !TheNavMesh->GetLadders().HasElement( const_cast<CNavLadder *>( pLadder ) ) )
	{
		lua_pushnil( L );
		return;
	}

	OPGMNavLadderHandle *pHandle = static_cast<OPGMNavLadderHandle *>( lua_newuserdata( L, sizeof( OPGMNavLadderHandle ) ) );
	pHandle->ladder = pLadder;
	pHandle->id = pLadder->GetID();
	pHandle->epoch = g_nOPGMNavMeshEpoch;
	luaL_getmetatable( L, "CNavLadder" );
	lua_setmetatable( L, -2 );
}

static int OPGM_NavLadderIsValid( lua_State *L )
{
	lua_pushboolean( L, OPGM_ResolveNavLadder( static_cast<const OPGMNavLadderHandle *>( luaL_testudata( L, 1, "CNavLadder" ) ) ) != NULL );
	return 1;
}

static int OPGM_NavLadderToString( lua_State *L )
{
	const CNavLadder *pLadder = OPGM_CheckLuaNavLadder( L, 1 );
	if ( pLadder )
		lua_pushfstring( L, "CNavLadder [%d]", (int)pLadder->GetID() );
	else
		lua_pushliteral( L, "[NULL CNavLadder]" );
	return 1;
}

static int OPGM_NavLadderGC( lua_State *L )
{
	// The mesh owns ladders. Collection only discards this Lua handle.
	return 0;
}

static int OPGM_NavLadderRemove( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavLadder *pLadder = OPGM_CheckLuaNavLadder( L, 1 );
	if ( pLadder )
	{
		if ( TheNavMesh->GetMarkedLadder() == pLadder )
			TheNavMesh->SetMarkedLadder( NULL );
		TheNavMesh->OnEditDestroyNotify( pLadder );
		TheNavMesh->GetLadders().FindAndRemove( pLadder );
		delete pLadder;
	}
	return 0;
}

static int OPGM_NavLadderConnectTo( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavLadder *pLadder = OPGM_CheckLuaNavLadder( L, 1 );
	CNavArea *pArea = OPGM_CheckLuaNavArea( L, 2 );
	if ( pLadder && pArea )
		pLadder->ConnectTo( pArea );
	return 0;
}

static int OPGM_NavLadderDisconnect( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavLadder *pLadder = OPGM_CheckLuaNavLadder( L, 1 );
	CNavArea *pArea = OPGM_CheckLuaNavArea( L, 2 );
	if ( pLadder && pArea )
		pLadder->Disconnect( pArea );
	return 0;
}

static int OPGM_NavLadderIsConnectedAtSide( lua_State *L )
{
	const CNavLadder *pLadder = OPGM_CheckLuaNavLadder( L, 1 );
	CNavArea *pArea = OPGM_CheckLuaNavArea( L, 2 );
	const int nSide = (int)luaL_checkinteger( L, 3 );
	if ( !pLadder || !pArea || nSide < 0 || nSide >= CNavLadder::NUM_LADDER_DIRECTIONS )
		return 0;
	lua_pushboolean( L, pLadder->IsConnected( pArea, (CNavLadder::LadderDirectionType)nSide ) );
	return 1;
}

static int OPGM_NavLadderGetPosAtHeight( lua_State *L )
{
	const CNavLadder *pLadder = OPGM_CheckLuaNavLadder( L, 1 );
	const float flHeight = (float)luaL_checknumber( L, 2 );
	if ( !pLadder || !IsFinite( flHeight ) )
		return 0;
	lua_pushvector( L, pLadder->GetPosAtHeight( flHeight ) );
	return 1;
}

static int OPGM_NavLadderGetID( lua_State *L )
{
	const CNavLadder *pLadder = OPGM_CheckLuaNavLadder( L, 1 );
	if ( !pLadder )
		return 0;
	lua_pushinteger( L, pLadder->GetID() );
	return 1;
}

static int OPGM_NavLadderGetNormal( lua_State *L )
{
	const CNavLadder *pLadder = OPGM_CheckLuaNavLadder( L, 1 );
	if ( !pLadder )
		return 0;
	lua_pushvector( L, pLadder->GetNormal() );
	return 1;
}

template < Vector CNavLadder::*member >
static int OPGM_NavLadderGetVector( lua_State *L )
{
	const CNavLadder *pLadder = OPGM_CheckLuaNavLadder( L, 1 );
	if ( !pLadder )
		return 0;
	lua_pushvector( L, pLadder->*member );
	return 1;
}

template < float CNavLadder::*member >
static int OPGM_NavLadderGetNumber( lua_State *L )
{
	const CNavLadder *pLadder = OPGM_CheckLuaNavLadder( L, 1 );
	if ( !pLadder )
		return 0;
	lua_pushnumber( L, pLadder->*member );
	return 1;
}

template < CNavArea *CNavLadder::*member >
static int OPGM_NavLadderGetArea( lua_State *L )
{
	const CNavLadder *pLadder = OPGM_CheckLuaNavLadder( L, 1 );
	PushNavArea( L, pLadder ? pLadder->*member : NULL );
	return 1;
}

template < CNavArea *CNavLadder::*member >
static int OPGM_NavLadderSetArea( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavLadder *pLadder = OPGM_CheckLuaNavLadder( L, 1 );
	CNavArea *pArea = OPGM_CheckLuaNavArea( L, 2 );
	if ( pLadder && pArea )
		pLadder->*member = pArea;
	return 0;
}

static const luaL_Reg s_OPGMNavLadderMethods[] =
{
	{ "__tostring", OPGM_NavLadderToString },
	{ "__gc", OPGM_NavLadderGC },
	{ "Remove", OPGM_NavLadderRemove },
	{ "ConnectTo", OPGM_NavLadderConnectTo },
	{ "Disconnect", OPGM_NavLadderDisconnect },
	{ "IsValid", OPGM_NavLadderIsValid },
	{ "GetPosAtHeight", OPGM_NavLadderGetPosAtHeight },
	{ "IsConnectedAtSide", OPGM_NavLadderIsConnectedAtSide },
	{ "SetBottomArea", OPGM_NavLadderSetArea<&CNavLadder::m_bottomArea> },
	{ "SetTopBehindArea", OPGM_NavLadderSetArea<&CNavLadder::m_topBehindArea> },
	{ "SetTopForwardArea", OPGM_NavLadderSetArea<&CNavLadder::m_topForwardArea> },
	{ "SetTopLeftArea", OPGM_NavLadderSetArea<&CNavLadder::m_topLeftArea> },
	{ "SetTopRightArea", OPGM_NavLadderSetArea<&CNavLadder::m_topRightArea> },
	{ "GetTopForwardArea", OPGM_NavLadderGetArea<&CNavLadder::m_topForwardArea> },
	{ "GetTopBehindArea", OPGM_NavLadderGetArea<&CNavLadder::m_topBehindArea> },
	{ "GetTopRightArea", OPGM_NavLadderGetArea<&CNavLadder::m_topRightArea> },
	{ "GetTopLeftArea", OPGM_NavLadderGetArea<&CNavLadder::m_topLeftArea> },
	{ "GetBottomArea", OPGM_NavLadderGetArea<&CNavLadder::m_bottomArea> },
	{ "GetID", OPGM_NavLadderGetID },
	{ "GetTop", OPGM_NavLadderGetVector<&CNavLadder::m_top> },
	{ "GetBottom", OPGM_NavLadderGetVector<&CNavLadder::m_bottom> },
	{ "GetNormal", OPGM_NavLadderGetNormal },
	{ "GetWidth", OPGM_NavLadderGetNumber<&CNavLadder::m_width> },
	{ "GetLength", OPGM_NavLadderGetNumber<&CNavLadder::m_length> },
	{ NULL, NULL }
};

static int CNavArea_GetID( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	lua_pushinteger( L, pArea ? (int)pArea->GetID() : 0 );
	return 1;
}

//-----------------------------------------------------------------------------
// An area can disappear when the mesh is edited or reloaded.
//-----------------------------------------------------------------------------
static int CNavArea_IsValid( lua_State *L )
{
	lua_pushboolean( L, CheckNavAreaAt( L, 1 ) != NULL );
	return 1;
}

static int CNavArea_GetCenter( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	lua_pushvector( L, pArea ? pArea->GetCenter() : vec3_origin );
	return 1;
}

static int CNavArea_GetSizeX( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	lua_pushnumber( L, pArea ? pArea->GetSizeX() : 0.0f );
	return 1;
}

static int CNavArea_GetSizeY( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	lua_pushnumber( L, pArea ? pArea->GetSizeY() : 0.0f );
	return 1;
}

static int CNavArea_GetZ( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );

	if ( pArea == NULL )
	{
		lua_pushnumber( L, 0.0f );
		return 1;
	}

	if ( lua_gettop( L ) >= 2 )
	{
		lua_pushnumber( L, pArea->GetZ( luaL_checkvector( L, 2 ) ) );
		return 1;
	}

	lua_pushnumber( L, pArea->GetZ( pArea->GetCenter() ) );
	return 1;
}

static int CNavArea_GetCorner( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	const int nCorner = (int)luaL_optnumber( L, 2, 0 );

	if ( pArea == NULL || nCorner < 0 || nCorner >= NUM_CORNERS )
	{
		lua_pushvector( L, vec3_origin );
		return 1;
	}

	lua_pushvector( L, pArea->GetCorner( (NavCornerType)nCorner ) );
	return 1;
}

static int CNavArea_Contains( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	lua_pushboolean( L, pArea ? pArea->Contains( luaL_checkvector( L, 2 ) ) : false );
	return 1;
}

static int CNavArea_GetClosestPoint( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );

	if ( pArea == NULL )
	{
		lua_pushvector( L, luaL_checkvector( L, 2 ) );
		return 1;
	}

	Vector close;
	pArea->GetClosestPointOnArea( luaL_checkvector( L, 2 ), &close );
	lua_pushvector( L, close );
	return 1;
}

static int CNavArea_GetRandomPoint( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	lua_pushvector( L, pArea ? pArea->GetRandomPoint() : vec3_origin );
	return 1;
}

static int CNavArea_IsFlat( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	lua_pushboolean( L, pArea ? pArea->IsFlat() : false );
	return 1;
}

static int CNavArea_IsUnderwater( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	lua_pushboolean( L, pArea ? pArea->IsUnderwater() : false );
	return 1;
}

static int CNavArea_IsCrouch( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	lua_pushboolean( L, pArea ? pArea->HasAttributes( NAV_MESH_CROUCH ) : false );
	return 1;
}

static int CNavArea_IsBlocked( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	int nTeam = (int)luaL_optinteger( L, 2, TEAM_ANY );
	if ( nTeam < 0 && nTeam != TEAM_ANY )
		return luaL_argerror( L, 2, "invalid navigation team" );
	lua_pushboolean( L, pArea && pArea->IsBlocked( nTeam, lua_toboolean( L, 3 ) ) );
	return 1;
}

static int OPGM_NavAreaEqual( lua_State *L )
{
	CNavArea *pArea = CheckNavAreaAt( L, 1 );
	lua_pushboolean( L, pArea && pArea == CheckNavAreaAt( L, 2 ) );
	return 1;
}

static int OPGM_NavAreaGetCostSoFar( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	lua_pushnumber( L, pArea ? pArea->GetCostSoFar() : 0.0f );
	return 1;
}

static int OPGM_NavAreaGetTotalCost( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	lua_pushnumber( L, pArea ? pArea->GetTotalCost() : 0.0f );
	return 1;
}

static int OPGM_NavAreaSetAttributes( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );
	if ( pArea )
		pArea->SetAttributes( (int)luaL_checkinteger( L, 2 ) );
	return 0;
}

static int CNavArea_GetAttributes( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	lua_pushinteger( L, pArea ? pArea->GetAttributes() : 0 );
	return 1;
}

// ⚠️ GMod's three attribute methods map onto Source's plural ones:
// CNavArea::HasAttributes( bits ) / SetAttributes( bits ) / RemoveAttributes( bits )
// (nav_area.h:296-299).  There is no single-bit setter in the engine, so
// SetAttribute() reads-modifies-writes and ClearAttribute() removes the bit.
static int CNavArea_HasAttribute( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	lua_pushboolean( L, pArea ? pArea->HasAttributes( (int)luaL_checknumber( L, 2 ) ) : false );
	return 1;
}

static int CNavArea_SetAttribute( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );

	if ( pArea )
		pArea->SetAttributes( pArea->GetAttributes() | (int)luaL_checknumber( L, 2 ) );

	return 0;
}

static int CNavArea_ClearAttribute( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );

	if ( pArea )
		pArea->RemoveAttributes( (int)luaL_checknumber( L, 2 ) );

	return 0;
}

//-----------------------------------------------------------------------------
// The hiding spots, which is the one area query base_nextbot itself uses
// (FindSpots -> area:GetHidingSpots(), sv_nextbot.lua:227).
//-----------------------------------------------------------------------------
struct CLuaHidingSpotCollector
{
	CUtlVector< Vector > m_spots;

	bool operator()( CNavArea *area )
	{
		if ( area == NULL )
			return true;

		const HidingSpotVector *pSpots = area->GetHidingSpots();

		if ( pSpots )
		{
			FOR_EACH_VEC( *pSpots, i )
			{
				const HidingSpot *pSpot = ( *pSpots )[ i ];

				if ( pSpot )
					m_spots.AddToTail( pSpot->GetPosition() );
			}
		}

		return true;
	}
};

static int CNavArea_GetHidingSpots( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	const int nFlags = (int)luaL_optinteger( L, 2, HidingSpot::IN_COVER );

	lua_newtable( L );

	if ( pArea == NULL )
		return 1;

	const HidingSpotVector *pSpots = pArea->GetHidingSpots();

	if ( pSpots == NULL )
		return 1;

	int n = 0;
	FOR_EACH_VEC( *pSpots, i )
	{
		const HidingSpot *pSpot = ( *pSpots )[ i ];

		if ( pSpot && ( pSpot->GetFlags() & nFlags ) )
		{
			lua_pushvector( L, pSpot->GetPosition() );
			lua_rawseti( L, -2, ++n );
		}
	}

	return 1;
}

//-----------------------------------------------------------------------------
// The neighbours.  GMod hands back a flat table of areas
// (CNavArea:GetAdjacentAreas()), so the four directions are walked here.
//-----------------------------------------------------------------------------
struct CLuaAdjacentCollector
{
	CUtlVector< CNavArea * > m_areas;

	bool Add( const NavConnectVector *pConnections )
	{
		if ( pConnections == NULL )
			return false;

		FOR_EACH_VEC( *pConnections, i )
		{
			CNavArea *pArea = ( *pConnections )[ i ].area;

			if ( pArea && !m_areas.HasElement( pArea ) )
				m_areas.AddToTail( pArea );
		}

		return true;
	}
};

static int CNavArea_GetAdjacentAreas( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );

	if ( pArea == NULL )
	{
		lua_newtable( L );
		return 1;
	}

	CLuaAdjacentCollector collector;

	for ( int dir = 0; dir < NUM_DIRECTIONS; ++dir )
		collector.Add( pArea->GetAdjacentAreas( (NavDirType)dir ) );

	lua_newtable( L );

	for ( int i = 0; i < collector.m_areas.Count(); ++i )
	{
		PushNavArea( L, collector.m_areas[i] );
		lua_rawseti( L, -2, i + 1 );
	}

	return 1;
}

static int CNavArea_GetAdjacentAreaCount( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );

	if ( pArea == NULL )
	{
		lua_pushinteger( L, 0 );
		return 1;
	}

	int nCount = 0;

	for ( int dir = 0; dir < NUM_DIRECTIONS; ++dir )
	{
		const NavConnectVector *pConnections = pArea->GetAdjacentAreas( (NavDirType)dir );

		if ( pConnections )
			nCount += pConnections->Count();
	}

	lua_pushinteger( L, nCount );
	return 1;
}

static int CNavArea_GetAdjacentArea( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );

	if ( pArea == NULL )
	{
		lua_pushnil( L );
		return 1;
	}

	const int dir = (int)luaL_checknumber( L, 2 );
	const int index = (int)luaL_optnumber( L, 3, 0 );

	if ( dir < 0 || dir >= NUM_DIRECTIONS || index < 0 )
	{
		lua_pushnil( L );
		return 1;
	}

	PushNavArea( L, pArea->GetAdjacentArea( (NavDirType)dir, index ) );
	return 1;
}

static int CNavArea_ComputeAdjacentConnectionHeightChange( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	CNavArea *pOther = CheckNavAreaAt( L, 2 );

	lua_pushnumber( L, ( pArea && pOther ) ? pArea->ComputeAdjacentConnectionHeightChange( pOther ) : 0.0f );
	return 1;
}

#include "lnavarea_methods.inc"

static int OPGM_NavAreaGetAdjacentAreasAtSide( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	const int nDirection = (int)luaL_checkinteger( L, 2 );
	const NavConnectVector *pConnections = pArea && nDirection >= 0 && nDirection < NUM_DIRECTIONS
		? pArea->GetAdjacentAreas( (NavDirType)nDirection ) : NULL;
	lua_createtable( L, pConnections ? pConnections->Count() : 0, 0 );
	if ( pConnections )
	{
		for ( int i = 0; i < pConnections->Count(); ++i )
		{
			PushNavArea( L, (*pConnections)[i].area );
			lua_rawseti( L, -2, i + 1 );
		}
	}
	return 1;
}

static int OPGM_NavAreaGetAdjacentCountAtSide( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	const int nDirection = (int)luaL_checkinteger( L, 2 );
	lua_pushinteger( L, pArea && nDirection >= 0 && nDirection < NUM_DIRECTIONS
		? pArea->GetAdjacentCount( (NavDirType)nDirection ) : 0 );
	return 1;
}

//-----------------------------------------------------------------------------
// navmesh.GetNavAreasInRadius / GetAllNavAreas / Find all collect areas, so they
// share one collector and one "push a table of areas" tail.
//-----------------------------------------------------------------------------
struct CLuaNavAreaCollector
{
	CLuaNavAreaCollector( float flStepUp, float flStepDown, CNavArea *pFrom )
	{
		m_flStepUp = flStepUp;
		m_flStepDown = flStepDown;
		m_pFrom = pFrom;
	}

	bool operator()( CNavArea *area )
	{
		if ( area == NULL )
			return true;

		// navmesh.Find( pos, radius, stepdown, stepup ): keep only what the
		// caller can actually step into / drop onto from the area we start on.
		if ( m_pFrom && ( m_flStepUp > 0.0f || m_flStepDown > 0.0f ) )
		{
			const float flDelta = m_pFrom->ComputeAdjacentConnectionHeightChange( area );

			if ( flDelta > 0.0f && m_flStepUp > 0.0f && flDelta > m_flStepUp )
				return true;

			if ( flDelta < 0.0f && m_flStepDown > 0.0f && -flDelta > m_flStepDown )
				return true;
		}

		m_areas.AddToTail( area );
		return true;
	}

	CUtlVector< CNavArea * > m_areas;
	float m_flStepUp;
	float m_flStepDown;
	CNavArea *m_pFrom;
};

static void PushNavAreaTable( lua_State *L, const CUtlVector< CNavArea * > &areas )
{
	lua_newtable( L );

	for ( int i = 0; i < areas.Count(); ++i )
	{
		PushNavArea( L, areas[i] );
		lua_rawseti( L, -2, i + 1 );
	}
}

#define LUA_NAVMESH_CHECK_LOADED() \
	if ( TheNavMesh == NULL ) { lua_pushnil( L ); return 1; }

static int navmesh_GetNavArea( lua_State *L )
{
	LUA_NAVMESH_CHECK_LOADED();

	const Vector &pos = luaL_checkvector( L, 1 );
	const float flBeneath = (float)luaL_optnumber( L, 2, 120.0f );

	PushNavArea( L, TheNavMesh->GetNavArea( pos, flBeneath ) );
	return 1;
}

static int navmesh_GetNearestNavArea( lua_State *L )
{
	LUA_NAVMESH_CHECK_LOADED();

	const Vector &pos = luaL_checkvector( L, 1 );
	// Earlier OpenGMod versions accepted maxDist directly after pos.
	const bool bLegacy = lua_isnumber( L, 2 ) && !lua_isboolean( L, 2 );
	const bool bAnyZ = !bLegacy && lua_toboolean( L, 2 ) != 0;
	const int nDistanceArg = bLegacy ? 2 : 3;
	const float flMaxDist = (float)luaL_optnumber( L, nDistanceArg, 10000.0f );
	const bool bCheckLOS = lua_toboolean( L, nDistanceArg + 1 ) != 0;
	const bool bCheckGround = lua_isnoneornil( L, nDistanceArg + 2 ) || lua_toboolean( L, nDistanceArg + 2 ) != 0;
	const int nTeam = (int)luaL_optinteger( L, nDistanceArg + 3, TEAM_ANY );

	PushNavArea( L, pos.IsValid() && IsFinite( flMaxDist ) && flMaxDist >= 0.0f ?
		TheNavMesh->GetNearestNavArea( pos, bAnyZ, flMaxDist, bCheckLOS, bCheckGround, nTeam ) : NULL );
	return 1;
}

static int navmesh_GetNavAreaByID( lua_State *L )
{
	LUA_NAVMESH_CHECK_LOADED();

	PushNavArea( L, TheNavMesh->GetNavAreaByID( (unsigned int)luaL_checknumber( L, 1 ) ) );
	return 1;
}

static int navmesh_GetNavAreaCount( lua_State *L )
{
	lua_pushinteger( L, TheNavMesh ? (int)TheNavMesh->GetNavAreaCount() : 0 );
	return 1;
}

static int navmesh_GetNavAreasInRadius( lua_State *L )
{
	LUA_NAVMESH_CHECK_LOADED();

	const Vector &pos = luaL_checkvector( L, 1 );
	const float flRadius = (float)luaL_checknumber( L, 2 );

	CLuaNavAreaCollector collector( 0.0f, 0.0f, NULL );
	TheNavMesh->ForAllAreasInRadius( collector, pos, flRadius );

	PushNavAreaTable( L, collector.m_areas );
	return 1;
}

static int navmesh_GetAllNavAreas( lua_State *L )
{
	LUA_NAVMESH_CHECK_LOADED();

	CLuaNavAreaCollector collector( 0.0f, 0.0f, NULL );
	TheNavMesh->ForAllAreas( collector );

	PushNavAreaTable( L, collector.m_areas );
	return 1;
}

static int navmesh_FindInBox( lua_State *L )
{
	const Vector &first = luaL_checkvector( L, 1 );
	const Vector &second = luaL_checkvector( L, 2 );
	NavAreaVector areas;
	if ( TheNavMesh && first.IsValid() && second.IsValid() )
	{
		Extent extent;
		VectorMin( first, second, extent.lo );
		VectorMax( first, second, extent.hi );
		TheNavMesh->CollectAreasOverlappingExtent( extent, &areas );
	}
	PushNavAreaTable( L, areas );
	return 1;
}

static int navmesh_GetEditCursorPosition( lua_State *L )
{
	lua_pushvector( L, TheNavMesh ? TheNavMesh->GetEditCursorPosition() : vec3_origin );
	return 1;
}

static int navmesh_GetMarkedArea( lua_State *L )
{
	PushNavArea( L, TheNavMesh ? TheNavMesh->GetMarkedArea() : NULL );
	return 1;
}

static int navmesh_SetMarkedArea( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );
	if ( TheNavMesh )
		TheNavMesh->SetMarkedArea( pArea && TheNavAreas.HasElement( pArea ) ? pArea : NULL );
	return 0;
}

//-----------------------------------------------------------------------------
// navmesh.Find( pos, radius, stepdown, stepup ) - base_nextbot's FindSpots uses
// it to gather candidate areas around a position (sv_nextbot.lua:217).
//-----------------------------------------------------------------------------
static int navmesh_Find( lua_State *L )
{
	LUA_NAVMESH_CHECK_LOADED();

	const Vector &pos = luaL_checkvector( L, 1 );
	const float flRadius = (float)luaL_optnumber( L, 2, 1000.0f );
	const float flStepDown = (float)luaL_optnumber( L, 3, 20.0f );
	const float flStepUp = (float)luaL_optnumber( L, 4, 20.0f );

	CNavArea *pFrom = TheNavMesh->GetNearestNavArea( pos, false, flRadius );

	CLuaNavAreaCollector collector( flStepUp, flStepDown, pFrom );
	TheNavMesh->ForAllAreasInRadius( collector, pos, flRadius );

	PushNavAreaTable( L, collector.m_areas );
	return 1;
}

static int navmesh_IsLoaded( lua_State *L )
{
	lua_pushboolean( L, TheNavMesh != NULL && TheNavMesh->IsLoaded() );
	return 1;
}

static int navmesh_IsGenerating( lua_State *L )
{
	lua_pushboolean( L, TheNavMesh != NULL && TheNavMesh->IsGenerating() );
	return 1;
}

// HL2SB GMod compat: navmesh.BeginGeneration() and navmesh.SetPlayerSpawnName().
//
// Wiki: BeginGeneration is server only and "starts the generation of a new
// navmesh ... highly resource intensive"; nextbot addons call it when a map has
// no nav mesh at all (their whole behaviour is dead without one), naming the
// entity class that counts as the player spawn first.  Both are thin wrappers
// over CNavMesh, whose generation pass already drives this fork's progress window.
static int navmesh_BeginGeneration( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	if ( TheNavMesh != NULL )
		TheNavMesh->BeginGeneration( false );

	return 0;
}

static int navmesh_SetPlayerSpawnName( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	const char *pszName = luaL_checkstring( L, 1 );

	if ( TheNavMesh != NULL )
		TheNavMesh->SetPlayerSpawnName( pszName );

	return 0;
}

static int navmesh_GetPlayerSpawnName( lua_State *L )
{
	lua_pushstring( L, TheNavMesh ? TheNavMesh->GetPlayerSpawnName() : "info_player_start" );
	return 1;
}

// HL2SB GMod compat: navmesh.AddWalkableSeed( pos, dir ) / ClearWalkableSeeds().
//
// Wiki: "Add this position and normal to the list of walkable positions, used
// before map generation with navmesh.BeginGeneration"; ClearWalkableSeeds "clears
// all the walkable positions, used before calling navmesh.BeginGeneration".
// npc_verity seeds the generation from every player spawn it can find (its
// npc_verity_learn command) and clears them again when the start fails.
//
// Both are the same CNavMesh calls the nav_mark_walkable / nav_clear_walkable_marks
// console commands make (nav_mesh.cpp:2696/2709).
static int navmesh_AddWalkableSeed( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	if ( TheNavMesh != NULL )
	{
		Vector pos = luaL_checkvector( L, 1 );
		Vector normal = luaL_checkvector( L, 2 );

		TheNavMesh->AddWalkableSeed( pos, normal );
	}

	return 0;
}

static int navmesh_ClearWalkableSeeds( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	if ( TheNavMesh != NULL )
		TheNavMesh->ClearWalkableSeeds();

	return 0;
}

static bool OPGM_IsNavCoordinate( const Vector &vec )
{
	return vec.IsValid() && fabsf( vec.x ) <= MAX_COORD_FLOAT &&
		fabsf( vec.y ) <= MAX_COORD_FLOAT && fabsf( vec.z ) <= MAX_COORD_FLOAT;
}

static int OPGM_NavMeshCreateArea( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	const Vector &vecStart = luaL_checkvector( L, 1 );
	const Vector &vecEnd = luaL_checkvector( L, 2 );
	CNavArea *pArea = NULL;
	if ( TheNavMesh && !TheNavMesh->IsGenerating() && OPGM_IsNavCoordinate( vecStart ) && OPGM_IsNavCoordinate( vecEnd ) &&
		vecStart.x != vecEnd.x && vecStart.y != vecEnd.y )
		pArea = TheNavMesh->OPGM_CreateNavArea( vecStart, vecEnd );
	PushNavArea( L, pArea );
	return 1;
}

static int OPGM_NavMeshCreateLadder( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	const Vector &vecTop = luaL_checkvector( L, 1 );
	const Vector &vecBottom = luaL_checkvector( L, 2 );
	const float flWidth = (float)luaL_checknumber( L, 3 );
	const Vector &vecDirection = luaL_checkvector( L, 4 );
	const float flMaxHeight = (float)luaL_optnumber( L, 5, 0.0f );
	CNavLadder *pLadder = NULL;
	if ( TheNavMesh && !TheNavMesh->IsGenerating() && OPGM_IsNavCoordinate( vecTop ) && OPGM_IsNavCoordinate( vecBottom ) &&
		vecTop.z > vecBottom.z && IsFinite( flWidth ) && flWidth > 0.0f && flWidth <= 2.0f * MAX_COORD_FLOAT &&
		vecDirection.IsValid() && IsFinite( flMaxHeight ) )
	{
		NavLadderVector &ladders = TheNavMesh->GetLadders();
		const int nPreviousCount = ladders.Count();
		TheNavMesh->CreateLadder( vecTop, vecBottom, flWidth, Vector2D( vecDirection.x, vecDirection.y ), flMaxHeight );
		if ( ladders.Count() > nPreviousCount )
			pLadder = ladders.Tail();
	}
	OPGM_PushLuaNavLadder( L, pLadder );
	return 1;
}

static int OPGM_NavMeshGetBlockedAreas( lua_State *L )
{
	if ( TheNavMesh )
		PushNavAreaTable( L, TheNavMesh->OPGM_GetBlockedAreas() );
	else
		lua_newtable( L );
	return 1;
}

static int OPGM_NavMeshGetGroundHeight( lua_State *L )
{
	const Vector &vecPosition = luaL_checkvector( L, 1 );
	float flHeight;
	Vector vecNormal;
	if ( !TheNavMesh || !OPGM_IsNavCoordinate( vecPosition ) || !TheNavMesh->GetGroundHeight( vecPosition, &flHeight, &vecNormal ) )
		return 0;
	lua_pushnumber( L, flHeight );
	lua_pushvector( L, vecNormal );
	return 2;
}

static int OPGM_NavMeshGetLadderByID( lua_State *L )
{
	const lua_Integer nID = luaL_checkinteger( L, 1 );
	OPGM_PushLuaNavLadder( L, TheNavMesh && nID >= 0 && (unsigned long long)nID <= UINT_MAX ?
		TheNavMesh->GetLadderByID( (unsigned int)nID ) : NULL );
	return 1;
}

static int OPGM_NavMeshGetMarkedLadder( lua_State *L )
{
	OPGM_PushLuaNavLadder( L, TheNavMesh ? TheNavMesh->GetMarkedLadder() : NULL );
	return 1;
}

static int OPGM_NavMeshSetMarkedLadder( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavLadder *pLadder = OPGM_CheckLuaNavLadder( L, 1 );
	if ( TheNavMesh )
		TheNavMesh->SetMarkedLadder( pLadder );
	return 0;
}

static int OPGM_NavMeshLoad( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	if ( TheNavMesh && GameRules() && !TheNavMesh->IsGenerating() && gpGlobals->mapname != NULL_STRING )
		TheNavMesh->Load();
	return 0;
}

static int OPGM_NavMeshReset( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	if ( TheNavMesh )
		TheNavMesh->Reset();
	return 0;
}

static int OPGM_NavMeshSave( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	if ( TheNavMesh && gpGlobals->mapname != NULL_STRING && !TheNavMesh->IsGenerating() )
		TheNavMesh->Save();
	return 0;
}

static const luaL_Reg s_LuaNavMeshFunctions[] =
{
	{ "CreateNavArea", OPGM_NavMeshCreateArea },
	{ "CreateNavLadder", OPGM_NavMeshCreateLadder },
	{ "GetBlockedAreas", OPGM_NavMeshGetBlockedAreas },
	{ "GetGroundHeight", OPGM_NavMeshGetGroundHeight },
	{ "GetNavLadderByID", OPGM_NavMeshGetLadderByID },
	{ "GetMarkedLadder", OPGM_NavMeshGetMarkedLadder },
	{ "SetMarkedLadder", OPGM_NavMeshSetMarkedLadder },
	{ "Load", OPGM_NavMeshLoad },
	{ "Reset", OPGM_NavMeshReset },
	{ "Save", OPGM_NavMeshSave },
	{ "FindInBox",				navmesh_FindInBox },
	{ "GetEditCursorPosition",	navmesh_GetEditCursorPosition },
	{ "GetMarkedArea",			navmesh_GetMarkedArea },
	{ "SetMarkedArea",			navmesh_SetMarkedArea },
	{ "GetPlayerSpawnName",		navmesh_GetPlayerSpawnName },
	{ "GetNavArea",					navmesh_GetNavArea },
	{ "GetNearestNavArea",			navmesh_GetNearestNavArea },
	{ "GetNavAreaByID",				navmesh_GetNavAreaByID },
	{ "GetNavAreaCount",			navmesh_GetNavAreaCount },
	{ "GetNavAreasInRadius",		navmesh_GetNavAreasInRadius },
	{ "GetAllNavAreas",				navmesh_GetAllNavAreas },
	{ "Find",						navmesh_Find },
	{ "IsLoaded",					navmesh_IsLoaded },
	{ "IsGenerating",				navmesh_IsGenerating },
	// HL2SB GMod compat (see the definitions above).
	{ "BeginGeneration",			navmesh_BeginGeneration },
	{ "SetPlayerSpawnName",			navmesh_SetPlayerSpawnName },
	{ "AddWalkableSeed",			navmesh_AddWalkableSeed },
	{ "ClearWalkableSeeds",			navmesh_ClearWalkableSeeds },
	{ NULL,							NULL }
};

//=============================================================================
// Path( "Follow" ) - the path follower, GMod's PathFollower.
//=============================================================================
struct OPGMPathHandle
{
	PathFollower *path;
	ChasePath *chase;
	unsigned int epoch;
	unsigned int objectRevision;
};

static OPGMPathHandle *OPGM_CheckPathHandle( lua_State *L )
{
	OPGMPathHandle *pHandle = static_cast<OPGMPathHandle *>( luaL_checkudata( L, 1, "PathFollower" ) );
	if ( pHandle->path && ( pHandle->epoch != g_nOPGMNavMeshEpoch ||
		pHandle->objectRevision != g_nOPGMNavObjectRevision ) )
	{
		pHandle->path->Invalidate();
		pHandle->epoch = g_nOPGMNavMeshEpoch;
		pHandle->objectRevision = g_nOPGMNavObjectRevision;
	}
	return pHandle;
}

static PathFollower *CheckPathFollower( lua_State *L )
{
	return OPGM_CheckPathHandle( L )->path;
}

static INextBot *CheckBotArg( lua_State *L, int nArg )
{
	CBaseEntity *pEntity = luaL_checkentity( L, nArg );

	return pEntity ? pEntity->MyNextBotPointer() : NULL;
}

static int PathFollower_SetMinLookAheadDistance( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );

	if ( pPath )
		pPath->SetMinLookAheadDistance( (float)luaL_checknumber( L, 2 ) );

	return 0;
}

static int PathFollower_SetGoalTolerance( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );

	if ( pPath )
		pPath->SetGoalTolerance( (float)luaL_checknumber( L, 2 ) );

	return 0;
}

static int PathFollower_Compute( lua_State *L )
{
	if ( s_pOPGMLuaPathSearch )
		return luaL_error( L, "cannot start another Lua path search inside an active search" );

	OPGMPathHandle *pHandle = OPGM_CheckPathHandle( L );
	PathFollower *pPath = pHandle->path;
	INextBot *pBot = CheckBotArg( L, 2 );
	if ( !pPath || pHandle->chase || !pBot )
	{
		lua_pushboolean( L, false );
		return 1;
	}

	Vector vecGoal;
	CBaseEntity *pSubject = lua_toentity( L, 3 );
	if ( pSubject )
	{
		vecGoal = pSubject->GetAbsOrigin();
	}
	else if ( lua_isnoneornil( L, 3 ) || lua_isboolean( L, 3 ) )
	{
		// Retain the local allowance for addons whose target disappeared.
		pPath->Invalidate();
		lua_pushboolean( L, false );
		return 1;
	}
	else
	{
		vecGoal = luaL_checkvector( L, 3 );
	}

	if ( !vecGoal.IsValid() )
	{
		pPath->Invalidate();
		lua_pushboolean( L, false );
		return 1;
	}

	const bool bHasGenerator = !lua_isnoneornil( L, 4 );
	if ( bHasGenerator )
		luaL_checktype( L, 4, LUA_TFUNCTION );

	OPGMLuaPathSearch search = { L, 4, pBot->GetEntity(), pSubject, pSubject != NULL, false, false, false };
	s_pOPGMLuaPathSearch = bHasGenerator ? &search : NULL;
	CLuaPathCost cost( pBot, s_pOPGMLuaPathSearch );
	const bool bComplete = pPath->Compute( pBot, vecGoal, cost );
	s_pOPGMLuaPathSearch = NULL;
	if ( search.aborted )
	{
		CNavArea::ClearSearchLists();
		if ( search.luaError )
			return lua_error( L );
	}
	lua_pushboolean( L, bComplete && pPath->IsValid() );
	return 1;
}

static int OPGM_PathChase( lua_State *L )
{
	if ( s_pOPGMLuaPathSearch )
		return luaL_error( L, "cannot start another Lua path search inside an active search" );

	ChasePath *pChase = OPGM_CheckPathHandle( L )->chase;
	if ( !pChase )
		return 0;

	INextBot *pBot = CheckBotArg( L, 2 );
	CBaseEntity *pTarget = luaL_checkentity( L, 3 );
	if ( pBot && pTarget )
	{
		const bool bHasGenerator = !lua_isnoneornil( L, 4 );
		if ( bHasGenerator )
			luaL_checktype( L, 4, LUA_TFUNCTION );

		OPGMLuaPathSearch search = { L, 4, pBot->GetEntity(), pTarget, true, false, false, false };
		s_pOPGMLuaPathSearch = bHasGenerator ? &search : NULL;
		CLuaPathCost cost( pBot, s_pOPGMLuaPathSearch );
		pChase->Update( pBot, pTarget, cost );
		s_pOPGMLuaPathSearch = NULL;
		if ( search.aborted )
		{
			CNavArea::ClearSearchLists();
			if ( search.luaError )
				return lua_error( L );
		}
	}
	return 0;
}

static int PathFollower_IsValid( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	lua_pushboolean( L, pPath ? pPath->IsValid() : false );
	return 1;
}

static int PathFollower_Invalidate( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	PathFollower *pPath = CheckPathFollower( L );

	if ( pPath )
		pPath->Invalidate();

	return 0;
}

static int PathFollower_Update( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	PathFollower *pPath = CheckPathFollower( L );
	INextBot *pBot = CheckBotArg( L, 2 );

	if ( pPath && pBot )
	{
		pPath->Update( pBot );

		// HL2SB diagnostic: the speed the locomotion is holding while the script is
		// following a path.  PathFollower::AdjustSpeed() writes it every update, so
		// a 0 here means the script never asked for a speed (or asked for 0) and the
		// bot will stand still with a perfectly valid path.
		static float s_flNextUpdateReport = 0.0f;
		float flNow = (float)gpGlobals->curtime;

		if ( hl2sb_nextbot_debug.GetBool() && flNow >= s_flNextUpdateReport )
		{
			s_flNextUpdateReport = flNow + 2.0f;

			ILocomotion *pMover = pBot->GetLocomotionInterface();

			Msg( "[HL2SB] Path: Update '%s' valid=%d desiredSpeed=%.0f actualSpeed=%.0f stuck=%d mover=%p\n",
				( pBot->GetEntity() != NULL ) ? pBot->GetEntity()->GetClassname() : "?",
				(int)pPath->IsValid(),
				pMover ? pMover->GetDesiredSpeed() : 0.0f,
				pMover ? pMover->GetVelocity().Length2D() : 0.0f,
				( pMover != NULL && pMover->IsStuck() ) ? 1 : 0,
				(void*)pMover );
		}
	}

	return 0;
}

static int PathFollower_Draw( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );

	if ( pPath )
		pPath->Draw();

	return 0;
}

static int PathFollower_GetAge( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	lua_pushnumber( L, pPath ? pPath->GetAge() : 0.0f );
	return 1;
}

static int PathFollower_GetLength( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	lua_pushnumber( L, pPath ? pPath->GetLength() : 0.0f );
	return 1;
}

static int PathFollower_GetStartPosition( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	lua_pushvector( L, pPath ? pPath->GetStartPosition() : vec3_origin );
	return 1;
}

static int PathFollower_GetEndPosition( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	lua_pushvector( L, pPath ? pPath->GetEndPosition() : vec3_origin );
	return 1;
}

static int PathFollower_GetCursorPosition( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	lua_pushnumber( L, pPath ? pPath->GetCursorPosition() : 0.0f );
	return 1;
}

// HL2SB GMod compat: PathFollower:GetPositionOnPath( distance ).
//
// Wiki: "Returns the vector position of distance along path".  GMod's class is
// named PathFollower and a nextbot uses it to recover from being stuck:
// npc_verity's ENT:OnStuck() walks the path cursor forward and teleports the bot to
// Path:GetPositionOnPath( newCursor ).
//
// Path::GetPosition() is the engine side of it, and it already answers
// vec3_origin for an invalid path and clamps a distance below the path start, so no
// extra guarding is needed here (NextBotPath.cpp).
static int PathFollower_GetPositionOnPath( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	float flDistance = (float)luaL_checknumber( L, 2 );

	lua_pushvector( L, pPath ? pPath->GetPosition( flDistance ) : vec3_origin );
	return 1;
}

static int PathFollower_MoveCursorToStart( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );

	if ( pPath )
		pPath->MoveCursorToStart();

	return 0;
}

static int PathFollower_MoveCursorToEnd( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );

	if ( pPath )
		pPath->MoveCursorToEnd();

	return 0;
}

static int PathFollower_MoveCursorToClosestPosition( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );

	if ( pPath )
		pPath->MoveCursorToClosestPosition( luaL_checkvector( L, 2 ) );

	return 0;
}

static int OPGM_PushPathSegment( lua_State *L, const Path *pPath, const Path::Segment *pSegment )
{
	if ( !pSegment )
		return 0;

	lua_createtable( L, 0, 11 );
	CNavArea *pArea = TheNavAreas.HasElement( pSegment->area ) ? pSegment->area : NULL;
	PushNavArea( L, pArea );
	lua_setfield( L, -2, "area" );
	OPGM_PushLuaNavLadder( L, pSegment->ladder );
	lua_setfield( L, -2, "ladder" );
	lua_pushvector( L, pSegment->pos );
	lua_setfield( L, -2, "pos" );
	lua_pushvector( L, pSegment->forward );
	lua_setfield( L, -2, "forward" );
	// The engine only fills stored portal fields for cardinal transitions.
	Vector vecPortal = vec3_origin;
	float flPortalHalfWidth = 0.0f;
	const Path::Segment *pPrior = pPath->PriorSegment( pSegment );
	if ( pArea && pPrior && pPrior->area && pPrior->area != pArea && pSegment->how >= GO_NORTH &&
	     pSegment->how <= GO_WEST && TheNavAreas.HasElement( pPrior->area ) )
		pPrior->area->ComputePortal( pArea, (NavDirType)pSegment->how, &vecPortal, &flPortalHalfWidth );
	lua_pushvector( L, vecPortal );
	lua_setfield( L, -2, "m_portalCenter" );
	lua_pushinteger( L, pSegment->type );
	lua_setfield( L, -2, "type" );
	lua_pushinteger( L, pSegment->how );
	lua_setfield( L, -2, "how" );
	lua_pushnumber( L, pSegment->length );
	lua_setfield( L, -2, "length" );
	lua_pushnumber( L, pSegment->distanceFromStart );
	lua_setfield( L, -2, "distanceFromStart" );
	lua_pushnumber( L, pSegment->curvature );
	lua_setfield( L, -2, "curvature" );
	lua_pushnumber( L, flPortalHalfWidth );
	lua_setfield( L, -2, "m_portalHalfWidth" );
	return 1;
}

static int PathFollower_GetCurrentGoal( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	return OPGM_PushPathSegment( L, pPath, pPath ? pPath->GetCurrentGoal() : NULL );
}

static int OPGM_PathFirstSegment( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	return OPGM_PushPathSegment( L, pPath, pPath ? pPath->FirstSegment() : NULL );
}

static int OPGM_PathLastSegment( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	return OPGM_PushPathSegment( L, pPath, pPath ? pPath->LastSegment() : NULL );
}

static int OPGM_PathNextSegment( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	const Path::Segment *pCurrent = pPath ? pPath->GetCurrentGoal() : NULL;
	return OPGM_PushPathSegment( L, pPath, pCurrent ? pPath->NextSegment( pCurrent ) : NULL );
}

static int OPGM_PathPriorSegment( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	const Path::Segment *pCurrent = pPath ? pPath->GetCurrentGoal() : NULL;
	return OPGM_PushPathSegment( L, pPath, pCurrent ? pPath->PriorSegment( pCurrent ) : NULL );
}

static int OPGM_PathGetAllSegments( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	lua_newtable( L );
	if ( pPath )
	{
		int i = 1;
		for ( const Path::Segment *pSegment = pPath->FirstSegment(); pSegment; pSegment = pPath->NextSegment( pSegment ) )
		{
			OPGM_PushPathSegment( L, pPath, pSegment );
			lua_rawseti( L, -2, i++ );
		}
	}
	return 1;
}

static int OPGM_PathGetClosestPosition( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	const Vector &vecPosition = luaL_checkvector( L, 2 );
	lua_pushvector( L, pPath ? pPath->GetClosestPosition( vecPosition ) : vec3_origin );
	return 1;
}

static int OPGM_PathGetCursorData( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	if ( !pPath || !pPath->IsValid() )
		return 0;

	const Path::Data &data = pPath->GetCursorData();
	lua_createtable( L, 0, 3 );
	lua_pushnumber( L, data.curvature );
	lua_setfield( L, -2, "curvature" );
	lua_pushvector( L, data.forward );
	lua_setfield( L, -2, "forward" );
	lua_pushvector( L, data.pos );
	lua_setfield( L, -2, "pos" );
	return 1;
}

static int OPGM_PathMoveCursor( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	const float flDistance = (float)luaL_checknumber( L, 2 );
	if ( pPath && pPath->IsValid() && IsFinite( flDistance ) )
		pPath->MoveCursor( flDistance, Path::PATH_RELATIVE_DISTANCE );
	return 0;
}

static int OPGM_PathMoveCursorTo( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	const float flDistance = (float)luaL_checknumber( L, 2 );
	if ( pPath && pPath->IsValid() && IsFinite( flDistance ) )
		pPath->MoveCursor( flDistance );
	return 0;
}

static int OPGM_PathResetAge( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	if ( pPath )
		pPath->OPGM_ResetAge();
	return 0;
}

static int OPGM_PathGetGoalTolerance( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	lua_pushnumber( L, pPath ? pPath->OPGM_GetGoalTolerance() : 0.0f );
	return 1;
}

static int OPGM_PathGetMinLookAheadDistance( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	lua_pushnumber( L, pPath ? pPath->OPGM_GetMinLookAheadDistance() : 0.0f );
	return 1;
}

static int OPGM_PathToString( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	lua_pushfstring( L, "PathFollower [%s]", pPath && pPath->IsValid() ? "valid" : "invalid" );
	return 1;
}

static int PathFollower_GetHindrance( lua_State *L )
{
	PathFollower *pPath = CheckPathFollower( L );
	lua_pushentity( L, pPath ? pPath->GetHindrance() : NULL );
	return 1;
}

// IsAtGoal() / CheckProgress() / AdjustSpeed() are PRIVATE on Source's
// PathFollower (NextBotPathFollow.h): they are the movement internals that
// Update() drives, not part of the interface, so they are not bound.

// the path owns its C++ object: free it when Lua collects the userdata
static int PathFollower_gc( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	OPGMPathHandle *pHandle = static_cast<OPGMPathHandle *>( luaL_checkudata( L, 1, "PathFollower" ) );
	delete pHandle->path;
	pHandle->path = NULL;
	pHandle->chase = NULL;
	return 0;
}

static const luaL_Reg s_LuaPathFollowerMethods[] =
{
	{ "SetMinLookAheadDistance",		PathFollower_SetMinLookAheadDistance },
	{ "SetGoalTolerance",				PathFollower_SetGoalTolerance },
	{ "Compute",						PathFollower_Compute },
	{ "IsValid",						PathFollower_IsValid },
	{ "Invalidate",						PathFollower_Invalidate },
	{ "Update",							PathFollower_Update },
	{ "Draw",							PathFollower_Draw },
	{ "GetAge",							PathFollower_GetAge },
	{ "GetLength",						PathFollower_GetLength },
	{ "GetStartPosition",				PathFollower_GetStartPosition },
	{ "GetEndPosition",					PathFollower_GetEndPosition },
	{ "GetCursorPosition",				PathFollower_GetCursorPosition },
	{ "GetPositionOnPath",				PathFollower_GetPositionOnPath },
	{ "MoveCursorToStart",				PathFollower_MoveCursorToStart },
	{ "MoveCursorToEnd",				PathFollower_MoveCursorToEnd },
	{ "MoveCursorToClosestPosition",	PathFollower_MoveCursorToClosestPosition },
	{ "GetCurrentGoal",					PathFollower_GetCurrentGoal },
	{ "GetHindrance",					PathFollower_GetHindrance },
	{ "__tostring", OPGM_PathToString },
	{ "Chase", OPGM_PathChase },
	{ "GetStart", PathFollower_GetStartPosition },
	{ "GetEnd", PathFollower_GetEndPosition },
	{ "GetMinLookAheadDistance", OPGM_PathGetMinLookAheadDistance },
	{ "GetGoalTolerance", OPGM_PathGetGoalTolerance },
	{ "GetClosestPosition", OPGM_PathGetClosestPosition },
	{ "GetCursorData", OPGM_PathGetCursorData },
	{ "MoveCursor", OPGM_PathMoveCursor },
	{ "MoveCursorTo", OPGM_PathMoveCursorTo },
	{ "ResetAge", OPGM_PathResetAge },
	{ "FirstSegment", OPGM_PathFirstSegment },
	{ "LastSegment", OPGM_PathLastSegment },
	{ "NextSegment", OPGM_PathNextSegment },
	{ "PriorSegment", OPGM_PathPriorSegment },
	{ "GetAllSegments", OPGM_PathGetAllSegments },
	{ NULL,								NULL }
};

//-----------------------------------------------------------------------------
// Path( name ) - GMod's factory for the two path types.
//
//-----------------------------------------------------------------------------
static int lua_Path( lua_State *L )
{
	const char *pszType = luaL_checkstring( L, 1 );
	const bool bChase = Q_stricmp( pszType, "Chase" ) == 0;
	if ( !bChase && Q_stricmp( pszType, "Follow" ) != 0 )
	{
		lua_pushnil( L );
		return 1;
	}

	OPGMPathHandle *pHandle = static_cast<OPGMPathHandle *>( lua_newuserdata( L, sizeof( OPGMPathHandle ) ) );
	pHandle->chase = bChase ? new ChasePath() : NULL;
	pHandle->path = pHandle->chase ? pHandle->chase : new PathFollower();
	pHandle->epoch = g_nOPGMNavMeshEpoch;
	pHandle->objectRevision = g_nOPGMNavObjectRevision;

	luaL_getmetatable( L, "PathFollower" );
	lua_setmetatable( L, -2 );
	return 1;
}

//-----------------------------------------------------------------------------
// Install: the navmesh library, the two metatables and the Path factory.
//
// Called when the first Lua nextbot is registered (a script can only want these
// from a nextbot), and only once.
//-----------------------------------------------------------------------------
void LuaNavMesh_Install( void )
{
	if ( L == NULL )
		return;

	// HL2SB: the guard has to be keyed on the STATE, not on the process.
	//
	// There is more than one lua_State -- the server and the client each own one,
	// and they are not created in a fixed order -- so a `static bool` let whoever
	// installed first win, and left every other state (and any state created
	// afterwards) without `Path()`, without the CNavArea/PathFollower metatables.
	// A nextbot's BehaveStart() then died on
	//
	//     attempt to call a nil value (global 'Path')
	//
	// leaving self.MovePath nil, which every later Think() hit again (108 times in
	// one session).  Installing twice into the same state is harmless -- the
	// globals and metatables are simply overwritten -- so the cheap, correct test
	// is whether this state already answers Path.
	lua_getglobal( L, "Path" );

	if ( lua_isfunction( L, -1 ) )
	{
		lua_pop( L, 1 );
		return;					// this state already has the surface
	}

	lua_pop( L, 1 );

	// navmesh.*
	luaL_register( L, "navmesh", s_LuaNavMeshFunctions );

	// CNavArea
	luaL_newmetatable( L, "CNavArea" );
	const luaL_Reg opgmNavAreaMethods[] =
	{
		{ "__eq", OPGM_NavAreaEqual },
		{ "HasAttributes", CNavArea_HasAttribute },
		{ "AddAttributes", CNavArea_SetAttribute },
		{ "RemoveAttributes", CNavArea_ClearAttribute },
		{ "SetAttributes", OPGM_NavAreaSetAttributes },
		{ "GetAdjacentCount", CNavArea_GetAdjacentAreaCount },
		{ "GetAdjacentAreasAtSide", OPGM_NavAreaGetAdjacentAreasAtSide },
		{ "GetAdjacentCountAtSide", OPGM_NavAreaGetAdjacentCountAtSide },
		{ "GetCostSoFar", OPGM_NavAreaGetCostSoFar },
		{ "GetTotalCost", OPGM_NavAreaGetTotalCost },
		{ "IsRoughlySquare", OPGM_NavAreaIsRoughlySquare },
		{ "IsDamaging", OPGM_NavAreaIsDamaging },
		{ "IsOpen", OPGM_NavAreaIsOpen },
		{ "IsClosed", OPGM_NavAreaIsClosed },
		{ "IsOverlappingArea", OPGM_NavAreaIsOverlappingArea },
		{ "IsCoplanar", OPGM_NavAreaIsCoplanar },
		{ "IsCompletelyVisible", OPGM_NavAreaIsCompletelyVisible },
		{ "IsPotentiallyVisible", OPGM_NavAreaIsPotentiallyVisible },
		{ "Draw", OPGM_NavAreaDraw },
		{ "DrawSpots", OPGM_NavAreaDrawSpots },
		{ "AddToOpenList", OPGM_NavAreaAddToOpenList },
		{ "UpdateOnOpenList", OPGM_NavAreaUpdateOnOpenList },
		{ "AddToClosedList", OPGM_NavAreaAddToClosedList },
		{ "RemoveFromClosedList", OPGM_NavAreaRemoveFromClosedList },
		{ "SetCostSoFar", OPGM_NavAreaSetCostSoFar },
		{ "SetTotalCost", OPGM_NavAreaSetTotalCost },
		{ "IsOpenListEmpty", OPGM_NavAreaIsOpenListEmpty },
		{ "ClearSearchLists", OPGM_NavAreaClearSearchLists },
		{ "PopOpenList", OPGM_NavAreaPopOpenList },
		{ "GetParent", OPGM_NavAreaGetParent },
		{ "GetParentHow", OPGM_NavAreaGetParentHow },
		{ "SetParent", OPGM_NavAreaSetParent },
		{ "ComputeGroundHeightChange", OPGM_NavAreaComputeGroundHeightChange },
		{ "ComputeDirection", OPGM_NavAreaComputeDirection },
		{ "IsOverlapping", OPGM_NavAreaIsOverlapping },
		{ "IsConnected", OPGM_NavAreaIsConnected },
		{ "IsConnectedAtSide", OPGM_NavAreaIsConnectedAtSide },
		{ "IsVisible", OPGM_NavAreaIsVisible },
		{ "IsPartiallyVisible", OPGM_NavAreaIsPartiallyVisible },
		{ "MarkAsDamaging", OPGM_NavAreaMarkAsDamaging },
		{ "MarkAsBlocked", OPGM_NavAreaMarkAsBlocked },
		{ "MarkAsUnblocked", OPGM_NavAreaMarkAsUnblocked },
		{ "SetCorner", OPGM_NavAreaSetCorner },
		{ "PlaceOnGround", OPGM_NavAreaPlaceOnGround },
		{ "GetLightIntensity", OPGM_NavAreaGetLightIntensity },
		{ "GetPlace", OPGM_NavAreaGetPlace },
		{ "SetPlace", OPGM_NavAreaSetPlace },
		{ "GetRandomAdjacentAreaAtSide", OPGM_NavAreaGetRandomAdjacentAreaAtSide },
		{ "Remove", OPGM_NavAreaRemove },
		{ "__tostring", OPGM_NavArea__tostring },
		{ "__gc", OPGM_NavArea__gc },
		{ "GetExtentInfo", OPGM_NavAreaGetExtentInfo },
		{ "GetAdjacentAreaDistances", OPGM_NavAreaGetAdjacentAreaDistances },
		{ "GetIncomingConnectionDistances", OPGM_NavAreaGetIncomingConnectionDistances },
		{ "GetIncomingConnections", OPGM_NavAreaGetIncomingConnections },
		{ "GetIncomingConnectionsAtSide", OPGM_NavAreaGetIncomingConnectionsAtSide },
		{ "GetLadders", OPGM_NavAreaGetLadders },
		{ "GetLaddersAtSide", OPGM_NavAreaGetLaddersAtSide },
		{ "GetExposedSpots", OPGM_NavAreaGetExposedSpots },
		{ "AddHidingSpot", OPGM_NavAreaAddHidingSpot },
		{ "GetVisibleAreas", OPGM_NavAreaGetVisibleAreas },
		{ "GetSpotEncounters", OPGM_NavAreaGetSpotEncounters },
		{ "ConnectTo", OPGM_NavAreaConnectTo },
		{ "Disconnect", OPGM_NavAreaDisconnect },
		{ NULL, NULL }
	};
	luaL_register( L, NULL, opgmNavAreaMethods );
	lua_pushvalue( L, -1 );
	lua_setfield( L, -2, "__index" );

	lua_pushcfunction( L, CNavArea_GetID );					lua_setfield( L, -2, "GetID" );
	lua_pushcfunction( L, CNavArea_IsValid );				lua_setfield( L, -2, "IsValid" );
	lua_pushcfunction( L, CNavArea_GetCenter );				lua_setfield( L, -2, "GetCenter" );
	lua_pushcfunction( L, CNavArea_GetSizeX );				lua_setfield( L, -2, "GetSizeX" );
	lua_pushcfunction( L, CNavArea_GetSizeY );				lua_setfield( L, -2, "GetSizeY" );
	lua_pushcfunction( L, CNavArea_GetZ );					lua_setfield( L, -2, "GetZ" );
	lua_pushcfunction( L, CNavArea_GetCorner );				lua_setfield( L, -2, "GetCorner" );
	lua_pushcfunction( L, CNavArea_Contains );				lua_setfield( L, -2, "Contains" );
	lua_pushcfunction( L, CNavArea_GetClosestPoint );		lua_setfield( L, -2, "GetClosestPoint" );
	// HL2SB GMod compat: GMod's method NAME is GetClosestPointOnArea (wiki) --
	// scp0492base's SpawnIn calls nav:GetClosestPointOnArea( pos ), and with
	// only "GetClosestPoint" registered that read was nil and every spawned
	// nextbot aborted its RunBehaviour on the navmesh sanity check.
	lua_pushcfunction( L, CNavArea_GetClosestPoint );		lua_setfield( L, -2, "GetClosestPointOnArea" );
	lua_pushcfunction( L, CNavArea_GetRandomPoint );		lua_setfield( L, -2, "GetRandomPoint" );
	lua_pushcfunction( L, CNavArea_IsFlat );				lua_setfield( L, -2, "IsFlat" );
	lua_pushcfunction( L, CNavArea_IsUnderwater );			lua_setfield( L, -2, "IsUnderwater" );
	lua_pushcfunction( L, CNavArea_IsCrouch );				lua_setfield( L, -2, "IsCrouch" );
	lua_pushcfunction( L, CNavArea_IsBlocked );				lua_setfield( L, -2, "IsBlocked" );
	lua_pushcfunction( L, CNavArea_GetAttributes );			lua_setfield( L, -2, "GetAttributes" );
	lua_pushcfunction( L, CNavArea_HasAttribute );			lua_setfield( L, -2, "HasAttribute" );
	lua_pushcfunction( L, CNavArea_SetAttribute );			lua_setfield( L, -2, "SetAttribute" );
	lua_pushcfunction( L, CNavArea_ClearAttribute );		lua_setfield( L, -2, "ClearAttribute" );
	lua_pushcfunction( L, CNavArea_GetHidingSpots );		lua_setfield( L, -2, "GetHidingSpots" );
	lua_pushcfunction( L, CNavArea_GetAdjacentAreas );		lua_setfield( L, -2, "GetAdjacentAreas" );
	lua_pushcfunction( L, CNavArea_GetAdjacentAreaCount );	lua_setfield( L, -2, "GetAdjacentAreaCount" );
	lua_pushcfunction( L, CNavArea_GetAdjacentArea );		lua_setfield( L, -2, "GetAdjacentArea" );
	lua_pushcfunction( L, CNavArea_ComputeAdjacentConnectionHeightChange );
	lua_setfield( L, -2, "ComputeAdjacentConnectionHeightChange" );

	lua_pop( L, 1 );

	// PathFollower
	luaL_newmetatable( L, "CNavLadder" );
	lua_pushvalue( L, -1 );
	lua_setfield( L, -2, "__index" );
	luaL_register( L, NULL, s_OPGMNavLadderMethods );
	lua_pop( L, 1 );

	luaL_newmetatable( L, "PathFollower" );
	lua_pushvalue( L, -1 );
	lua_setfield( L, -2, "__index" );

	// the path owns its C++ object: free it when Lua collects the userdata
	lua_pushcfunction( L, PathFollower_gc );
	lua_setfield( L, -2, "__gc" );

	luaL_register( L, NULL, s_LuaPathFollowerMethods );
	lua_pop( L, 1 );

	// Path( name )
	lua_pushcfunction( L, lua_Path );
	lua_setglobal( L, "Path" );

	if ( hl2sb_dev_msgs.GetBool() )
		Msg( "[HL2SB] navmesh + Path() Lua surface installed\n" );
}

#endif // LUA_SDK
