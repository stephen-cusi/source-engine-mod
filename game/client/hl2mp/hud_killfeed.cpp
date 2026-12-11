//========= Copyright Valve Corporation, All rights reserved. ============//
// Native pickup hook delivery for gamemode HUDs. Death notices are produced
// by the gamemode's server net protocol and drawn by its Lua panel.
#include "cbase.h"
#include "igamesystem.h"
#include "GameEventListener.h"
#include "c_baseplayer.h"
#include "c_basecombatweapon.h"
#ifdef LUA_SDK
#include "luamanager.h"
#include "lbaseentity_shared.h"
#include "usermessages.h"
#endif
#include "tier0/memdbgon.h"

#ifdef LUA_SDK
static void MsgFunc_WeaponPickup( bf_read &msg );
#endif

// Deliver pickup hooks without requiring a VGUI panel in HudLayout.res.
class CGModPickupDispatcher : public CAutoGameSystemPerFrame, public CGameEventListener
{
public:
	CGModPickupDispatcher() : CAutoGameSystemPerFrame( "CGModPickupDispatcher" ) {}

	virtual void PostInit() OVERRIDE
	{
		ListenForGameEvent( "item_pickup" );
#if defined( HL2SB ) && defined( LUA_SDK )
		usermessages->HookMessage( "WeaponPickup", MsgFunc_WeaponPickup );
#endif
	}

	virtual void Shutdown() OVERRIDE
	{
		StopListeningForAllEvents();
		m_PendingPickups.Purge();
	}

	virtual void LevelInitPreEntity() OVERRIDE
	{
		m_PendingPickups.Purge();
	}

	virtual void LevelShutdownPostEntity() OVERRIDE
	{
		m_PendingPickups.Purge();
	}

	virtual void Update( float frametime ) OVERRIDE
	{
		(void)frametime;
#ifdef LUA_SDK
		FlushPickups();
#endif
	}

	virtual void FireGameEvent( IGameEvent *event ) OVERRIDE
	{
#ifdef LUA_SDK
		if ( event != NULL && !Q_stricmp( event->GetName(), "item_pickup" ) )
		{
			DispatchPickup( event->GetInt( "userid", 0 ), event->GetString( "item", "" ),
							event->GetInt( "amount", 0 ), event->GetBool( "weapon", false ) );
		}
#endif
	}

#ifdef LUA_SDK
	void ReceiveWeaponPickup( unsigned int nWeaponHandle )
	{
		DispatchPickup( 0, "", 0, true, nWeaponHandle );
	}
#endif

private:
	struct PendingPickup_t
	{
		int iUserID;
		char szItem[64];
		int iAmount;
		bool bWeapon;
		unsigned int nWeaponHandle;
		float flExpire;
	};

	CUtlVector<PendingPickup_t> m_PendingPickups;

#ifdef LUA_SDK
	void DispatchPickup( int iUserID, const char *pszItem, int iAmount, bool bWeapon,
						unsigned int nWeaponHandle = INVALID_NETWORKED_EHANDLE_VALUE );
	void FlushPickups();
	void PushPickupHook( int iUserID, const char *pszItem, int iAmount, bool bWeapon,
						C_BaseCombatWeapon *pPickupWeapon, bool bOwnerMessage );
	C_BaseCombatWeapon *FindPickupWeapon( const char *pszItem, unsigned int nWeaponHandle );
#endif
};

static CGModPickupDispatcher g_GModPickupDispatcher;

#ifdef LUA_SDK
static void MsgFunc_WeaponPickup( bf_read &msg )
{
	const unsigned int nWeaponHandle = static_cast<unsigned int>( msg.ReadLong() );
	if ( !msg.IsOverflowed() && nWeaponHandle < INVALID_NETWORKED_EHANDLE_VALUE )
		g_GModPickupDispatcher.ReceiveWeaponPickup( nWeaponHandle );
}

C_BaseCombatWeapon *CGModPickupDispatcher::FindPickupWeapon( const char *pszItem, unsigned int nWeaponHandle )
{
	C_BasePlayer *pLocal = C_BasePlayer::GetLocalPlayer();
	if ( pLocal == NULL )
		return NULL;

	const bool bOwnerMessage = ( nWeaponHandle != INVALID_NETWORKED_EHANDLE_VALUE );
	for ( int i = 0; i < MAX_WEAPONS; i++ )
	{
		C_BaseCombatWeapon *pIter = pLocal->GetWeapon( i );
		if ( !pIter )
			continue;

		bool bMatches;
		if ( bOwnerMessage )
		{
			const CBaseHandle &handle = pIter->GetRefEHandle();
			const unsigned int nSerial = handle.GetSerialNumber() & ( ( 1u << NUM_NETWORKED_EHANDLE_SERIAL_NUMBER_BITS ) - 1 );
			const unsigned int nEncoded = handle.GetEntryIndex() | ( nSerial << MAX_EDICT_BITS );
			bMatches = ( nEncoded == nWeaponHandle );
		}
		else
		{
			bMatches = !Q_stricmp( pIter->GetClassname(), pszItem );
		}
		if ( !bMatches )
			continue;

		// Inventory handles can resolve before the weapon's OnDataChanged
		// binds its Lua instance. The HUD captures GetPrintName at dispatch.
		if ( pIter->IsScripted() && ( L == NULL || !lua_isrefvalid( L, pIter->m_nTableReference ) ) )
			return NULL;

		return pIter;
	}

	return NULL;
}

//-----------------------------------------------------------------------------
// Purpose: Queue weapon pickups for HUD update after the network snapshot.
//			Other pickups only wait while the local player is unavailable.
//-----------------------------------------------------------------------------
void CGModPickupDispatcher::DispatchPickup( int iUserID, const char *pszItem, int iAmount, bool bWeapon,
											unsigned int nWeaponHandle )
{
	if ( pszItem == NULL )
		pszItem = "";

	C_BasePlayer *pLocal = C_BasePlayer::GetLocalPlayer();

	if ( bWeapon || pLocal == NULL || !pLocal->IsAlive() )
	{
		for ( int i = 0; i < m_PendingPickups.Count(); i++ )
		{
			if ( m_PendingPickups[i].iUserID == iUserID &&
				 m_PendingPickups[i].nWeaponHandle == nWeaponHandle &&
				 !Q_stricmp( m_PendingPickups[i].szItem, pszItem ) )
				return;		// already queued, expiry untouched
		}

		if ( m_PendingPickups.Count() < 32 )
		{
			PendingPickup_t p;
			p.iUserID = iUserID;
			Q_strncpy( p.szItem, pszItem, sizeof( p.szItem ) );
			p.iAmount = iAmount;
			p.bWeapon = bWeapon;
			p.nWeaponHandle = nWeaponHandle;
			p.flExpire = gpGlobals->curtime + 5.0f;
			m_PendingPickups.AddToTail( p );
		}
		return;
	}

	PushPickupHook( iUserID, pszItem, iAmount, false, NULL, false );
}

//-----------------------------------------------------------------------------
// Purpose: Flush queued pickups - called from Update (every frame). A
//			weapon entry waits for its initialized entity until the 5s expiry; a ready
//			local player flushes everything else at once.
//-----------------------------------------------------------------------------
void CGModPickupDispatcher::FlushPickups( void )
{
	if ( m_PendingPickups.Count() == 0 )
		return;

	C_BasePlayer *pLocal = C_BasePlayer::GetLocalPlayer();
	bool bReady = ( pLocal != NULL && pLocal->IsAlive() );
	float flNow = gpGlobals->curtime;

	for ( int i = 0; i < m_PendingPickups.Count(); )
	{
		PendingPickup_t p = m_PendingPickups[i];
		bool bExpired = ( p.flExpire <= flNow );

		if ( !bReady )
		{
			if ( bExpired )
				m_PendingPickups.Remove( i );
			else
				++i;
			continue;
		}

		C_BaseCombatWeapon *pWeapon = p.bWeapon ? FindPickupWeapon( p.szItem, p.nWeaponHandle ) : NULL;

		if ( p.bWeapon && pWeapon == NULL && !bExpired )
		{
			++i;		// snapshot still coming - retry next frame
			continue;
		}

		m_PendingPickups.Remove( i );
		if ( p.bWeapon && pWeapon == NULL )
			continue;
		PushPickupHook( p.iUserID, p.szItem, p.iAmount, p.bWeapon, pWeapon,
						p.nWeaponHandle != INVALID_NETWORKED_EHANDLE_VALUE );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Deliver the original pickup hooks with their native arguments.
//-----------------------------------------------------------------------------
void CGModPickupDispatcher::PushPickupHook( int iUserID, const char *pszItem, int iAmount, bool bWeapon,
										   C_BaseCombatWeapon *pPickupWeapon, bool bOwnerMessage )
{
	C_BasePlayer *pLocal = C_BasePlayer::GetLocalPlayer();
	if ( pLocal == NULL || ( !bOwnerMessage && engine->GetPlayerForUserID( iUserID ) != pLocal->entindex() ) )
		return;

	if ( bWeapon )
	{
		if ( pPickupWeapon == NULL )
			return;
		BEGIN_LUA_CALL_HOOK( "HUDWeaponPickedUp" );
			lua_pushentity( L, pPickupWeapon );
		END_LUA_CALL_HOOK( 1, 0 );
		return;
	}

	const int nLength = Q_strlen( pszItem );
	if ( nLength > 5 && !Q_stricmp( pszItem + nLength - 5, "_ammo" ) )
	{
		BEGIN_LUA_CALL_HOOK( "HUDAmmoPickedUp" );
			lua_pushlstring( L, pszItem, nLength - 5 );
			lua_pushinteger( L, iAmount );
		END_LUA_CALL_HOOK( 2, 0 );
		return;
	}

	BEGIN_LUA_CALL_HOOK( "HUDItemPickedUp" );
		lua_pushstring( L, pszItem );
	END_LUA_CALL_HOOK( 1, 0 );
}


#endif
