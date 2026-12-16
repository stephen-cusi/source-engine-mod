#ifndef OPGM_IPLAYERLICENSE_H
#define OPGM_IPLAYERLICENSE_H

#include "tier0/basetypes.h"

#define OPGM_PLAYER_LICENSE_INTERFACE_VERSION "OPGMPlayerLicense001"

class IOPGMPlayerLicense
{
public:
	virtual uint64 GetOwnerSteamID64( int iPlayerIndex ) = 0;
};

#endif // OPGM_IPLAYERLICENSE_H
