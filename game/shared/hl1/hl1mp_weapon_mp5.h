//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose:		Projectile shot from the MP5 
//
// $Workfile:     $
// $Date:         $
//
//-----------------------------------------------------------------------------
// $Log: $
//
// $NoKeywords: $
//=============================================================================//

#ifndef	WEAPONMP5_H
#define	WEAPONMP5_H

#ifdef CLIENT_DLL
#else
#include "hl1/hl1_basegrenade.h"
#endif
#include "hl1mp_basecombatweapon_shared.h"

#ifdef CLIENT_DLL
class CGrenadeMP5;
#else
#endif

#ifdef CLIENT_DLL
#define CWeaponMP5 C_WeaponMP5
#endif

class CWeaponMP5 : public CBaseHL1MPCombatWeapon
{
	DECLARE_CLASS( CWeaponMP5, CBaseHL1MPCombatWeapon );
public:

	DECLARE_NETWORKCLASS(); 
	DECLARE_PREDICTABLE();

	CWeaponMP5();

	void	Precache( void );
	void	PrimaryAttack( void );
	void	SecondaryAttack( void );
	void	DryFire( void );
	void	WeaponIdle( void );

//	DECLARE_SERVERCLASS();
	DECLARE_DATADESC();
#ifndef CLIENT_DLL
#ifdef HL2SB
	int CapabilitiesGet() override { return bits_CAP_WEAPON_RANGE_ATTACK1; }
	float GetFireRate() override { return 0.75f; }
	int GetMinBurst() override { return 2; }
	int GetMaxBurst() override { return 5; }
	float GetMinRestTime() override { return GetFireRate(); }
	float GetMaxRestTime() override { return GetFireRate(); }
	void Operator_HandleAnimEvent( animevent_t *pEvent, CBaseCombatCharacter *pOperator ) override
	{
		if ( pEvent->pSource == this && ( pEvent->event == EVENT_WEAPON_SMG1 ||
			pEvent->event == EVENT_WEAPON_AR2 || pEvent->event == EVENT_WEAPON_PISTOL_FIRE ) )
			FireNPCEvent( pOperator, false );
		else
			BaseClass::Operator_HandleAnimEvent( pEvent, pOperator );
	}
#endif
	DECLARE_ACTTABLE();
#endif
};


#endif	//WEAPONMP5_H
