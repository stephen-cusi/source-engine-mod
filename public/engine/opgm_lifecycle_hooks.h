#ifndef OPGM_LIFECYCLE_HOOKS_H
#define OPGM_LIFECYCLE_HOOKS_H

// Optional game interfaces for engine-owned lifecycle events.
#define OPGM_CLIENT_LIFECYCLE_HOOKS_VERSION "OPGMClientLifecycleHooks001"
#define OPGM_SERVER_LIFECYCLE_HOOKS_VERSION "OPGMServerLifecycleHooks002"

struct edict_t;

enum
{
	OPGM_CLIENT_LUA_ERROR_MESSAGE = 2,
	OPGM_CLIENT_LUA_ERROR_BYTES = 4096,
};

class IOPGMClientLifecycleHooks
{
public:
	virtual bool ShouldShowPauseMenu() = 0;
	virtual void ClientSignOnStateChanged( int nPlayerIndex, int nOldState, int nNewState ) = 0;
};

class IOPGMServerLifecycleHooks
{
public:
	virtual void ClientSignOnStateChanged( int nUserID, int nOldState, int nNewState ) = 0;
	virtual void ClientLuaError( edict_t *pSender, const char *pszReport ) = 0;
};

#endif
