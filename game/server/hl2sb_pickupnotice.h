// HL2SB: Player:SetSuppressPickupNotices( bool ) support.
//
// GMod gives scripts a switch that mutes the per-player pickup toasts; the
// NVG addon flips it around its weapon give/strip so equipping the goggles
// doesn't spam "Picked up ..." on the pickup HUD.  The flag lives in a
// server-side side table (no CBasePlayer layout change) keyed by entindex +
// handle serial so a recycled player slot cannot inherit a stale mute, and
// pickup notice emitters check it before sending a HUD notification.

#ifndef HL2SB_PICKUPNOTICE_H
#define HL2SB_PICKUPNOTICE_H

class CBasePlayer;
class CBaseCombatWeapon;

void HL2SB_SetPickupNoticeSuppressed( CBasePlayer *pPlayer, bool bSuppressed );
bool HL2SB_IsPickupNoticeSuppressed( CBasePlayer *pPlayer );
void HL2SB_NotifyWeaponPickup( CBasePlayer *pPlayer, CBaseCombatWeapon *pWeapon );
void HL2SB_NotifyAmmoPickup( CBasePlayer *pPlayer, const char *pszAmmoName, int nGiven );

#endif // HL2SB_PICKUPNOTICE_H
