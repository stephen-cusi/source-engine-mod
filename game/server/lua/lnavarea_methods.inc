void OPGM_RejectLuaNavMutation( lua_State *L );
CNavLadder *OPGM_CheckLuaNavLadder( lua_State *L, int nArgument );


struct OPGM_NavAreaLuaAccess
{
	static const SpotEncounterVector &GetEncounters( const CNavArea &area )
	{
		return area.m_spotEncounters;
	}

	static void AddHidingSpot( CNavArea &area, const Vector &position, int flags )
	{
		if ( area.m_hidingSpots.Count() >= 255 )
			return;

		HidingSpot *pSpot = TheNavMesh->CreateHidingSpot();
		if ( !pSpot )
			return;

		pSpot->SetPosition( position );
		pSpot->SetFlags( flags );
		pSpot->m_area = &area;
		area.m_hidingSpots.AddToTail( pSpot );
	}

	static void DetachHidingSpots( CNavArea &area )
	{
		for ( int i = 0; i < area.m_hidingSpots.Count(); ++i )
		{
			HidingSpot *pSpot = area.m_hidingSpots[i];
			if ( pSpot && pSpot->m_area == &area )
				pSpot->m_area = NULL;
		}
	}
};

static int OPGM_NavAreaGetExtentInfo( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	if ( !pArea )
		return 0;

	Extent extent;
	pArea->GetExtent( &extent );
	lua_createtable( L, 0, 5 );
	lua_pushvector( L, extent.hi );
	lua_setfield( L, -2, "hi" );
	lua_pushvector( L, extent.lo );
	lua_setfield( L, -2, "lo" );
	lua_pushnumber( L, extent.SizeX() );
	lua_setfield( L, -2, "SizeX" );
	lua_pushnumber( L, extent.SizeY() );
	lua_setfield( L, -2, "SizeY" );
	lua_pushnumber( L, extent.SizeZ() );
	lua_setfield( L, -2, "SizeZ" );
	return 1;
}

static int OPGM_NavAreaGetConnections( lua_State *L, bool bIncoming, bool bDistances, bool bRequireDirection )
{
	CNavArea *pArea = CheckNavArea( L );
	const int nDirection = bRequireDirection || !lua_isnoneornil( L, 2 ) ? (int)luaL_checkinteger( L, 2 ) : NUM_DIRECTIONS;
	lua_newtable( L );

	if ( !pArea || nDirection < 0 || nDirection > NUM_DIRECTIONS || ( bRequireDirection && nDirection == NUM_DIRECTIONS ) )
		return 1;

	int nIndex = 1;
	for ( int i = 0; i < NUM_DIRECTIONS; ++i )
	{
		if ( nDirection != NUM_DIRECTIONS && nDirection != i )
			continue;
		const NavDirType direction = (NavDirType)i;
		const NavConnectVector *pConnections = bIncoming ? pArea->GetIncomingConnections( direction ) : pArea->GetAdjacentAreas( direction );
		for ( int j = 0; j < pConnections->Count(); ++j )
		{
			const NavConnect &connection = (*pConnections)[j];
			if ( bDistances )
				lua_createtable( L, 0, 3 );
			PushNavArea( L, connection.area );
			if ( bDistances )
			{
				lua_setfield( L, -2, "area" );
				lua_pushnumber( L, connection.length );
				lua_setfield( L, -2, "dist" );
				lua_pushinteger( L, i );
				lua_setfield( L, -2, "dir" );
			}
			lua_rawseti( L, -2, nIndex++ );
		}
	}
	return 1;
}

static int OPGM_NavAreaGetAdjacentAreaDistances( lua_State *L )
{
	return OPGM_NavAreaGetConnections( L, false, true, false );
}

static int OPGM_NavAreaGetIncomingConnectionDistances( lua_State *L )
{
	return OPGM_NavAreaGetConnections( L, true, true, false );
}

static int OPGM_NavAreaGetIncomingConnections( lua_State *L )
{
	lua_settop( L, 1 );
	return OPGM_NavAreaGetConnections( L, true, false, false );
}

static int OPGM_NavAreaGetIncomingConnectionsAtSide( lua_State *L )
{
	return OPGM_NavAreaGetConnections( L, true, false, true );
}

static int OPGM_NavAreaGetConnectedLadders( lua_State *L, bool bRequireDirection )
{
	CNavArea *pArea = CheckNavArea( L );
	const int nDirection = bRequireDirection ? (int)luaL_checkinteger( L, 2 ) : CNavLadder::NUM_LADDER_DIRECTIONS;
	lua_newtable( L );
	if ( !pArea || nDirection < 0 || nDirection > CNavLadder::NUM_LADDER_DIRECTIONS ||
		( bRequireDirection && nDirection == CNavLadder::NUM_LADDER_DIRECTIONS ) )
		return 1;

	int nIndex = 1;
	for ( int i = 0; i < CNavLadder::NUM_LADDER_DIRECTIONS; ++i )
	{
		if ( nDirection != CNavLadder::NUM_LADDER_DIRECTIONS && nDirection != i )
			continue;
		const NavLadderConnectVector *pLadders = pArea->GetLadders( (CNavLadder::LadderDirectionType)i );
		for ( int j = 0; j < pLadders->Count(); ++j )
		{
			OPGM_PushLuaNavLadder( L, (*pLadders)[j].ladder );
			lua_rawseti( L, -2, nIndex++ );
		}
	}
	return 1;
}

static int OPGM_NavAreaGetLadders( lua_State *L )
{
	return OPGM_NavAreaGetConnectedLadders( L, false );
}

static int OPGM_NavAreaGetLaddersAtSide( lua_State *L )
{
	return OPGM_NavAreaGetConnectedLadders( L, true );
}

static int OPGM_NavAreaGetExposedSpots( lua_State *L )
{
	lua_settop( L, 1 );
	lua_pushinteger( L, HidingSpot::EXPOSED );
	return CNavArea_GetHidingSpots( L );
}

static int OPGM_NavAreaAddHidingSpot( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );
	const Vector vecPosition = luaL_checkvector( L, 2 );
	const int nFlags = (int)luaL_optinteger( L, 3, 7 );
	if ( !vecPosition.IsValid() )
		return luaL_argerror( L, 2, "finite position expected" );
	if ( pArea && TheNavMesh )
		OPGM_NavAreaLuaAccess::AddHidingSpot( *pArea, vecPosition, nFlags );
	return 0;
}

static int OPGM_NavAreaGetVisibleAreas( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	const bool bIncludePotential = lua_toboolean( L, 2 );
	lua_newtable( L );
	if ( pArea )
	{
		int nIndex = 1;
		auto addArea = [L, &nIndex]( CNavArea *pVisible )
		{
			PushNavArea( L, pVisible );
			lua_rawseti( L, -2, nIndex++ );
			return true;
		};
		if ( bIncludePotential )
			pArea->ForAllPotentiallyVisibleAreas( addArea );
		else
			pArea->ForAllCompletelyVisibleAreas( addArea );
	}
	return 1;
}

static int OPGM_NavAreaGetSpotEncounters( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	if ( !pArea )
		return 0;
	const SpotEncounterVector &encounters = OPGM_NavAreaLuaAccess::GetEncounters( *pArea );
	lua_createtable( L, encounters.Count(), 0 );
	for ( int i = 0; i < encounters.Count(); ++i )
	{
		const SpotEncounter *pEncounter = encounters[i];
		if ( !pEncounter )
			continue;

		lua_createtable( L, 0, 7 );
		PushNavArea( L, pEncounter->from.area );
		lua_setfield( L, -2, "from" );
		PushNavArea( L, pEncounter->to.area );
		lua_setfield( L, -2, "to" );
		lua_pushinteger( L, pEncounter->fromDir );
		lua_setfield( L, -2, "from_dir" );
		lua_pushinteger( L, pEncounter->toDir );
		lua_setfield( L, -2, "to_dir" );
		lua_pushvector( L, pEncounter->path.from );
		lua_setfield( L, -2, "from_pos" );
		lua_pushvector( L, pEncounter->path.to );
		lua_setfield( L, -2, "to_pos" );

		lua_createtable( L, pEncounter->spots.Count(), 0 );
		for ( int j = 0; j < pEncounter->spots.Count(); ++j )
		{
			const HidingSpot *pSpot = pEncounter->spots[j].spot;
			if ( !pSpot )
				continue;
			lua_createtable( L, 0, 3 );
			lua_pushvector( L, pSpot->GetPosition() );
			lua_setfield( L, -2, "pos" );
			lua_pushinteger( L, pSpot->GetFlags() );
			lua_setfield( L, -2, "flags" );
			CNavArea *pSpotArea = const_cast<CNavArea *>( pSpot->GetArea() );
			PushNavArea( L, TheNavAreas.Find( pSpotArea ) != TheNavAreas.InvalidIndex() ? pSpotArea : NULL );
			lua_setfield( L, -2, "area" );
			lua_rawseti( L, -2, j + 1 );
		}
		lua_setfield( L, -2, "spots" );
		lua_rawseti( L, -2, i + 1 );
	}
	return 1;
}

static int OPGM_NavAreaConnectTo( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );
	if ( !pArea )
		return 0;

	if ( luaL_testudata( L, 2, "CNavLadder" ) )
	{
		CNavLadder *pLadder = OPGM_CheckLuaNavLadder( L, 2 );
		if ( pLadder )
			pArea->ConnectTo( pLadder );
	}
	else
	{
		CNavArea *pOther = CheckNavAreaAt( L, 2 );
		if ( pOther && pOther != pArea )
		{
			Vector vecOther = pOther->GetCenter();
			pArea->ConnectTo( pOther, pArea->ComputeDirection( &vecOther ) );
		}
	}
	return 0;
}

static int OPGM_NavAreaDisconnect( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );
	if ( !pArea )
		return 0;

	if ( luaL_testudata( L, 2, "CNavLadder" ) )
	{
		CNavLadder *pLadder = OPGM_CheckLuaNavLadder( L, 2 );
		if ( pLadder )
			pArea->Disconnect( pLadder );
	}
	else
	{
		CNavArea *pOther = CheckNavAreaAt( L, 2 );
		if ( pOther )
			pArea->Disconnect( pOther );
	}
	return 0;
}

static int OPGM_NavAreaIsRoughlySquare( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	lua_pushboolean( L, pArea && pArea->IsRoughlySquare() );
	return 1;
}

static int OPGM_NavAreaIsDamaging( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	lua_pushboolean( L, pArea && pArea->IsDamaging() );
	return 1;
}

static int OPGM_NavAreaIsOpen( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	lua_pushboolean( L, pArea && pArea->IsOpen() );
	return 1;
}

static int OPGM_NavAreaIsClosed( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	lua_pushboolean( L, pArea && pArea->IsClosed() );
	return 1;
}

static int OPGM_NavAreaIsOverlappingArea( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	CNavArea *pOther = CheckNavAreaAt( L, 2 );
	lua_pushboolean( L, pArea && pOther && pArea->IsOverlapping( pOther ) );
	return 1;
}

static int OPGM_NavAreaIsCoplanar( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	CNavArea *pOther = CheckNavAreaAt( L, 2 );
	lua_pushboolean( L, pArea && pOther && pArea->IsCoplanar( pOther ) );
	return 1;
}

static int OPGM_NavAreaIsCompletelyVisible( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	CNavArea *pOther = CheckNavAreaAt( L, 2 );
	lua_pushboolean( L, pArea && pOther && pArea->IsCompletelyVisible( pOther ) );
	return 1;
}

static int OPGM_NavAreaIsPotentiallyVisible( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	CNavArea *pOther = CheckNavAreaAt( L, 2 );
	lua_pushboolean( L, pArea && pOther && pArea->IsPotentiallyVisible( pOther ) );
	return 1;
}

static int OPGM_NavAreaDraw( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	if ( pArea )
		pArea->Draw();
	return 0;
}

static int OPGM_NavAreaDrawSpots( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	if ( pArea )
		pArea->DrawHidingSpots();
	return 0;
}

static int OPGM_NavAreaAddToOpenList( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );
	if ( pArea && !pArea->IsOpen() )
		pArea->AddToOpenList();
	return 0;
}

static int OPGM_NavAreaUpdateOnOpenList( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );
	if ( pArea && pArea->IsOpen() )
		pArea->UpdateOnOpenList();
	return 0;
}

static int OPGM_NavAreaAddToClosedList( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );
	if ( pArea )
		pArea->AddToClosedList();
	return 0;
}

static int OPGM_NavAreaRemoveFromClosedList( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );
	if ( pArea )
		pArea->RemoveFromClosedList();
	return 0;
}

static int OPGM_NavAreaSetCostSoFar( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );
	const float flCost = (float)luaL_checknumber( L, 2 );
	if ( !IsFinite( flCost ) || flCost < 0.0f )
		return luaL_argerror( L, 2, "finite non-negative cost expected" );
	if ( pArea )
		pArea->SetCostSoFar( flCost );
	return 0;
}

static int OPGM_NavAreaSetTotalCost( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );
	const float flCost = (float)luaL_checknumber( L, 2 );
	if ( !IsFinite( flCost ) || flCost < 0.0f )
		return luaL_argerror( L, 2, "finite non-negative cost expected" );
	if ( pArea )
		pArea->SetTotalCost( flCost );
	return 0;
}

static int OPGM_NavAreaIsOpenListEmpty( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	lua_pushboolean( L, !pArea || CNavArea::IsOpenListEmpty() );
	return 1;
}

static int OPGM_NavAreaClearSearchLists( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	if ( CheckNavArea( L ) )
		CNavArea::ClearSearchLists();
	return 0;
}

static int OPGM_NavAreaPopOpenList( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	PushNavArea( L, CheckNavArea( L ) ? CNavArea::PopOpenList() : NULL );
	return 1;
}

static int OPGM_NavAreaGetParent( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	PushNavArea( L, pArea ? pArea->GetParent() : NULL );
	return 1;
}

static int OPGM_NavAreaGetParentHow( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	lua_pushinteger( L, pArea ? pArea->GetParentHow() : NUM_TRAVERSE_TYPES );
	return 1;
}

static int OPGM_NavAreaSetParent( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );
	CNavArea *pParent = CheckNavAreaAt( L, 2 );
	const int nHow = (int)luaL_optinteger( L, 3, NUM_TRAVERSE_TYPES );
	if ( nHow < 0 || nHow > NUM_TRAVERSE_TYPES )
		return luaL_argerror( L, 3, "invalid navigation traversal type" );
	if ( pArea )
		pArea->SetParent( pParent, (NavTraverseType)nHow );
	return 0;
}

static int OPGM_NavAreaComputeGroundHeightChange( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	CNavArea *pOther = CheckNavAreaAt( L, 2 );
	lua_pushnumber( L, pArea && pOther ? pArea->ComputeGroundHeightChange( pOther ) : 0.0f );
	return 1;
}

static int OPGM_NavAreaComputeDirection( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	Vector vecPoint = luaL_checkvector( L, 2 );
	lua_pushinteger( L, pArea ? pArea->ComputeDirection( &vecPoint ) : NUM_DIRECTIONS );
	return 1;
}

static int OPGM_NavAreaIsOverlapping( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	const Vector vecPoint = luaL_checkvector( L, 2 );
	const float flTolerance = (float)luaL_optnumber( L, 3, 0.0f );
	lua_pushboolean( L, pArea && pArea->IsOverlapping( vecPoint, flTolerance ) );
	return 1;
}

static int OPGM_NavAreaIsConnected( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	CNavArea *pOther = CheckNavAreaAt( L, 2 );
	lua_pushboolean( L, pArea && pOther && pArea->IsConnected( pOther, NUM_DIRECTIONS ) );
	return 1;
}

static int OPGM_NavAreaIsConnectedAtSide( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	CNavArea *pOther = CheckNavAreaAt( L, 2 );
	const int nDirection = (int)luaL_checkinteger( L, 3 );
	lua_pushboolean( L, pArea && pOther && nDirection >= 0 && nDirection < NUM_DIRECTIONS &&
		pArea->IsConnected( pOther, (NavDirType)nDirection ) );
	return 1;
}

static int OPGM_NavAreaIsVisible( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	const Vector vecEye = luaL_checkvector( L, 2 );
	Vector vecVisible = vec3_origin;
	lua_pushboolean( L, pArea && pArea->IsVisible( vecEye, &vecVisible ) );
	lua_pushvector( L, vecVisible );
	return 2;
}

static int OPGM_NavAreaIsPartiallyVisible( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	const Vector vecEye = luaL_checkvector( L, 2 );
	CBaseEntity *pIgnore = lua_isnoneornil( L, 3 ) ? NULL : lua_toentity( L, 3 );
	lua_pushboolean( L, pArea && pArea->IsPartiallyVisible( vecEye, pIgnore ) );
	return 1;
}

static int OPGM_NavAreaMarkAsDamaging( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );
	const float flDuration = (float)luaL_checknumber( L, 2 );
	if ( !IsFinite( flDuration ) )
		return luaL_argerror( L, 2, "finite duration expected" );
	if ( pArea )
		pArea->MarkAsDamaging( flDuration );
	return 0;
}

static int OPGM_NavAreaMarkAsBlocked( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );
	const int nTeam = (int)luaL_optinteger( L, 2, TEAM_ANY );
	if ( nTeam < 0 && nTeam != TEAM_ANY )
		return luaL_argerror( L, 2, "invalid navigation team" );
	if ( pArea )
		pArea->MarkAsBlocked( nTeam, NULL );
	return 0;
}

static int OPGM_NavAreaMarkAsUnblocked( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );
	const int nTeam = (int)luaL_optinteger( L, 2, TEAM_ANY );
	if ( nTeam < 0 && nTeam != TEAM_ANY )
		return luaL_argerror( L, 2, "invalid navigation team" );
	if ( pArea )
		pArea->UnblockArea( nTeam );
	return 0;
}

static int OPGM_NavAreaSetCorner( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );
	const int nCorner = (int)luaL_checkinteger( L, 2 );
	const Vector vecPosition = luaL_checkvector( L, 3 );
	if ( nCorner < 0 || nCorner > NUM_CORNERS )
		return luaL_argerror( L, 2, "invalid navigation corner" );
	if ( !vecPosition.IsValid() )
		return luaL_argerror( L, 3, "finite position expected" );
	if ( pArea )
		pArea->SetCorner( (NavCornerType)nCorner, vecPosition );
	return 0;
}

static int OPGM_NavAreaPlaceOnGround( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );
	const int nCorner = (int)luaL_checkinteger( L, 2 );
	if ( nCorner < 0 || nCorner > NUM_CORNERS )
		return luaL_argerror( L, 2, "invalid navigation corner" );
	if ( pArea )
		pArea->PlaceOnGround( (NavCornerType)nCorner );
	return 0;
}

static int OPGM_NavAreaGetLightIntensity( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	float flIntensity = 0.0f;
	if ( pArea )
		flIntensity = lua_isnoneornil( L, 2 ) ? pArea->GetLightIntensity() : pArea->GetLightIntensity( luaL_checkvector( L, 2 ) );
	lua_pushnumber( L, flIntensity );
	return 1;
}

static int OPGM_NavAreaGetPlace( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	const char *pszName = pArea && TheNavMesh ? TheNavMesh->PlaceToName( pArea->GetPlace() ) : NULL;
	lua_pushstring( L, pszName ? pszName : "" );
	return 1;
}

static int OPGM_NavAreaSetPlace( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );
	const char *pszPlace = luaL_checkstring( L, 2 );
	const Place place = TheNavMesh ? TheNavMesh->NameToPlace( pszPlace ) : UNDEFINED_PLACE;
	const bool bSet = pArea && ( place != UNDEFINED_PLACE || !*pszPlace );
	if ( bSet )
		pArea->SetPlace( place );
	lua_pushboolean( L, bSet );
	return 1;
}

static int OPGM_NavAreaGetRandomAdjacentAreaAtSide( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	const int nDirection = (int)luaL_checkinteger( L, 2 );
	CNavArea *pAdjacent = NULL;
	if ( pArea && nDirection >= 0 && nDirection < NUM_DIRECTIONS )
	{
		const NavDirType direction = (NavDirType)nDirection;
		const int nCount = pArea->GetAdjacentCount( direction );
		if ( nCount )
			pAdjacent = pArea->GetAdjacentArea( direction, RandomInt( 0, nCount - 1 ) );
	}
	PushNavArea( L, pAdjacent );
	return 1;
}

static int OPGM_NavAreaRemove( lua_State *L )
{
	OPGM_RejectLuaNavMutation( L );
	CNavArea *pArea = CheckNavArea( L );
	if ( pArea && TheNavMesh )
	{
		if ( pArea->IsOpen() )
			pArea->RemoveFromOpenList();
		OPGM_NavAreaLuaAccess::DetachHidingSpots( *pArea );
		TheNavAreas.FindAndRemove( pArea );
		TheNavMesh->OnEditDestroyNotify( pArea );
		TheNavMesh->DestroyArea( pArea );
	}
	return 0;
}

static int OPGM_NavArea__tostring( lua_State *L )
{
	CNavArea *pArea = CheckNavArea( L );
	if ( pArea )
		lua_pushfstring( L, "CNavArea [%d]", (int)pArea->GetID() );
	else
		lua_pushliteral( L, "CNavArea [NULL]" );
	return 1;
}

static int OPGM_NavArea__gc( lua_State *L )
{
	OPGMNavAreaHandle *pHandle = static_cast<OPGMNavAreaHandle *>( luaL_testudata( L, 1, "CNavArea" ) );
	if ( pHandle )
		pHandle->area = NULL;
	return 0;
}
