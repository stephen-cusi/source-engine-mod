#ifndef HL2SB_LUA_ERROR_REPORT_H
#define HL2SB_LUA_ERROR_REPORT_H

// Local IPC between the game modules sharing lua_shared. No network payload.
enum HL2SBLuaErrorRealm
{
	HL2SB_LUA_ERROR_CLIENT,
	HL2SB_LUA_ERROR_SERVER,
	HL2SB_LUA_ERROR_MENU,
};

struct HL2SBLocalLuaError
{
	HL2SBLuaErrorRealm realm;
	char message[512];
	char traceback[2048];
};

#ifndef HL2SB_LOCAL_LUA_ERROR_API
#define HL2SB_LOCAL_LUA_ERROR_API
#endif

extern "C" HL2SB_LOCAL_LUA_ERROR_API void HL2SB_QueueLocalLuaError( HL2SBLuaErrorRealm realm, const char *message, const char *traceback );
extern "C" HL2SB_LOCAL_LUA_ERROR_API bool HL2SB_DequeueLocalLuaError( HL2SBLocalLuaError *error );

#endif
