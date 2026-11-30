#ifndef HL2SB_MENU_LIFECYCLE_H
#define HL2SB_MENU_LIFECYCLE_H

#include "vgui/VGUI.h"

#define HL2SB_MENU_LIFECYCLE_VERSION "HL2SBMenuLifecycle001"

class IHL2SBMenuLifecycle
{
public:
	virtual void CloseTransientDialogs() = 0;
};

#define HL2SB_MAP_LOADING_BROWSER_VERSION "HL2SBMapLoadingBrowser002"

struct HL2SBMapLoadingDetails
{
	const char *serverName;
	const char *serverURL;
	const char *mapName;
	const char *steamID;
	const char *gameMode;
	const char *language;
	int maxPlayers;
	float volume;
	int filesTotal;
	int filesNeeded;
};

class IHL2SBMapLoadingBrowser
{
public:
	virtual vgui::VPANEL Start() = 0;
	virtual void Update( const HL2SBMapLoadingDetails &details, const char *status ) = 0;
	virtual void Stop() = 0;
};

#endif
