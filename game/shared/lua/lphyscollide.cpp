#include "cbase.h"
#include "lua.hpp"
#include "mathlib/lvector.h"
#include "cmodel.h"
#include "engine/ivmodelinfo.h"
#include "physics.h"
#include "utlvector.h"
#include "vcollide.h"

#include "tier0/memdbgon.h"

namespace
{
const char *const OPGMPhysCollideMeta = "PhysCollide";

struct OPGMPhysCollide
{
	CPhysCollide *pCollide;
};

OPGMPhysCollide &OPGM_CheckPhysCollide( lua_State *L )
{
	return *static_cast<OPGMPhysCollide *>( luaL_checkudata( L, 1, OPGMPhysCollideMeta ) );
}

OPGMPhysCollide &OPGM_PushPhysCollide( lua_State *L )
{
	OPGMPhysCollide *shape = static_cast<OPGMPhysCollide *>( lua_newuserdata( L, sizeof( OPGMPhysCollide ) ) );
	shape->pCollide = NULL;
	luaL_getmetatable( L, OPGMPhysCollideMeta );
	lua_setmetatable( L, -2 );
	return *shape;
}

int OPGM_PhysCollideDestroy( lua_State *L )
{
	OPGMPhysCollide &shape = OPGM_CheckPhysCollide( L );
	CPhysCollide *pCollide = shape.pCollide;
	shape.pCollide = NULL;
	if ( pCollide && physcollision )
		physcollision->DestroyCollide( pCollide );
	return 0;
}

int OPGM_PhysCollideIsValid( lua_State *L )
{
	lua_pushboolean( L, OPGM_CheckPhysCollide( L ).pCollide != NULL );
	return 1;
}

int OPGM_PhysCollideToString( lua_State *L )
{
	lua_pushstring( L, OPGM_CheckPhysCollide( L ).pCollide ? "PhysCollide" : "PhysCollide [NULL]" );
	return 1;
}

void OPGM_SortPhysCollideBounds( Vector &mins, Vector &maxs )
{
	for ( int axis = 0; axis < 3; ++axis )
	{
		if ( mins[axis] > maxs[axis] )
		{
			const float lower = maxs[axis];
			maxs[axis] = mins[axis];
			mins[axis] = lower;
		}
	}
}

int OPGM_PhysCollideTraceBox( lua_State *L )
{
	const OPGMPhysCollide &shape = OPGM_CheckPhysCollide( L );
	if ( !shape.pCollide )
		return luaL_error( L, "Tried to use a null PhysCollide!" );

	const Vector origin = luaL_checkvector( L, 2 );
	const QAngle angles = luaL_checkangle( L, 3 );
	const Vector start = luaL_checkvector( L, 4 );
	const Vector end = luaL_checkvector( L, 5 );
	Vector mins = luaL_checkvector( L, 6 );
	Vector maxs = luaL_checkvector( L, 7 );
	if ( !physcollision || !origin.IsValid() || !angles.IsValid() ||
		 !start.IsValid() || !end.IsValid() || !mins.IsValid() || !maxs.IsValid() )
	{
		lua_pushboolean( L, false );
		return 1;
	}

	OPGM_SortPhysCollideBounds( mins, maxs );
	Ray_t ray;
	ray.Init( start, end, mins, maxs );
	trace_t trace;
	physcollision->TraceBox( ray, shape.pCollide, origin, angles, &trace );
	if ( !trace.DidHit() )
	{
		lua_pushboolean( L, false );
		return 1;
	}
	lua_pushvector( L, trace.endpos );
	lua_pushvector( L, trace.plane.normal );
	lua_pushnumber( L, trace.fraction );
	return 3;
}

int OPGM_CreatePhysCollideBox( lua_State *L )
{
	Vector mins = luaL_checkvector( L, 1 );
	Vector maxs = luaL_checkvector( L, 2 );
	OPGMPhysCollide &shape = OPGM_PushPhysCollide( L );
	if ( !physcollision || !mins.IsValid() || !maxs.IsValid() )
		return 1;

	OPGM_SortPhysCollideBounds( mins, maxs );
	const Vector size = maxs - mins;
	if ( !size.IsValid() || size.x < 0.0001 || size.y < 0.0001 || size.z < 0.0001 )
		return 1;

	CPhysConvex *pConvex = physcollision->BBoxToConvex( mins, maxs );
	if ( pConvex )
		shape.pCollide = physcollision->ConvertConvexToCollide( &pConvex, 1 );
	return 1;
}

CPhysCollide *OPGM_RebuildPhysCollide( CPhysCollide *pSource )
{
	ICollisionQuery *pQuery = physcollision->CreateQueryModel( pSource );
	if ( !pQuery )
		return NULL;

	CUtlVector<CPhysConvex *> hulls;
	CUtlVector<Vector> vertices;
	CUtlVector<Vector *> vertexPointers;
	for ( int hull = 0; hull < pQuery->ConvexCount(); ++hull )
	{
		const int triangles = pQuery->TriangleCount( hull );
		if ( triangles < 3 )
			continue;

		vertices.SetCount( triangles * 3 );
		vertexPointers.SetCount( vertices.Count() );
		for ( int triangle = 0; triangle < triangles; ++triangle )
			pQuery->GetTriangleVerts( hull, triangle, &vertices[triangle * 3] );
		for ( int vertex = 0; vertex < vertices.Count(); ++vertex )
			vertexPointers[vertex] = &vertices[vertex];

		CPhysConvex *pConvex = physcollision->ConvexFromVerts( vertexPointers.Base(), vertexPointers.Count() );
		if ( pConvex )
			hulls.AddToTail( pConvex );
	}
	physcollision->DestroyQueryModel( pQuery );
	return physcollision->ConvertConvexToCollide( hulls.Base(), hulls.Count() );
}

int OPGM_CreatePhysCollidesFromModel( lua_State *L )
{
	size_t length;
	const char *pszModel = luaL_checklstring( L, 1, &length );
	if ( !physcollision || !modelinfo || length < 2 || static_cast<signed char>( pszModel[0] ) <= ' ' )
		return 0;

	const int model = modelinfo->GetModelIndex( pszModel );
	const vcollide_t *pCollision = model >= 0 ? modelinfo->GetVCollide( model ) : NULL;
	if ( !pCollision )
		return 0;

	// Returned userdata owns standalone solids that can outlive the source model.
	lua_createtable( L, pCollision->solidCount, 0 );
	for ( int i = 0; i < pCollision->solidCount; ++i )
	{
		if ( !pCollision->solids[i] )
			return 0;
		OPGMPhysCollide &shape = OPGM_PushPhysCollide( L );
		shape.pCollide = OPGM_RebuildPhysCollide( pCollision->solids[i] );
		lua_rawseti( L, -2, i + 1 );
	}
	return 1;
}

const luaL_Reg OPGMPhysCollideMethods[] = {
	{ "Destroy", OPGM_PhysCollideDestroy },
	{ "IsValid", OPGM_PhysCollideIsValid },
	{ "TraceBox", OPGM_PhysCollideTraceBox },
	{ "__gc", OPGM_PhysCollideDestroy },
	{ "__tostring", OPGM_PhysCollideToString },
	{ NULL, NULL }
};
}

LUALIB_API int luaopen_PhysCollide( lua_State *L )
{
	luaL_newmetatable( L, OPGMPhysCollideMeta );
	luaL_register( L, NULL, OPGMPhysCollideMethods );
	lua_pushvalue( L, -1 );
	lua_setfield( L, -2, "__index" );
	lua_pushcfunction( L, OPGM_CreatePhysCollideBox );
	lua_setglobal( L, "CreatePhysCollideBox" );
	lua_pushcfunction( L, OPGM_CreatePhysCollidesFromModel );
	lua_setglobal( L, "CreatePhysCollidesFromModel" );
	return 1;
}
