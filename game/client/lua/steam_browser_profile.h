#ifndef STEAM_BROWSER_PROFILE_H
#define STEAM_BROWSER_PROFILE_H

// A browser login supplies local presentation data only. It never authenticates a player.
const char *HL2SB_GetLocalSteamBrowserName();
bool HL2SB_PaintLocalSteamBrowserAvatar( int wide, int tall );

#endif
