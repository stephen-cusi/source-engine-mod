#ifndef HL2SB_LUA_SAVERESTORE_H
#define HL2SB_LUA_SAVERESTORE_H

struct lua_State;
class ISaveRestoreBlockHandler;

int luaopen_SaveRestore( lua_State *state );
ISaveRestoreBlockHandler *HL2SB_GetLuaSaveRestoreBlockHandler();
#ifndef CLIENT_DLL
class CBaseEntity;
class ISave;
class IRestore;
void HL2SB_SaveLuaEntity( CBaseEntity *entity, ISave &save );
void HL2SB_RestoreLuaEntity( CBaseEntity *entity, IRestore &restore, int entityEnd );
#endif

#endif
