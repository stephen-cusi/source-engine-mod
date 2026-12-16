#ifndef OPGM_WORLDCLICK_H
#define OPGM_WORLDCLICK_H

class Vector;

// Internal usercmd bit, removed before the server dispatches input hooks.
// Commands without this bit use the existing delta format.
static const int OPGM_WorldClickButton = 1 << 30;

#ifdef CLIENT_DLL
class CViewSetup;
bool HL2SB_GetWorldClickDirection( Vector &direction, const CViewSetup *setup );
bool OPGM_WantsWorldClicking();
bool OPGM_IsLocalWorldClickingDisabled();
#endif

#endif
