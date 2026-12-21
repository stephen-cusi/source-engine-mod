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
CBaseEntity *OPGM_CreateEntityForRestore( const char *className );
void OPGM_SaveEntityLuaFields( CBaseEntity *entity, ISave &save );
void OPGM_RestoreEntityLuaFields( CBaseEntity *entity, IRestore &restore );
void OPGM_RestoreEntityWithLuaBounds( CBaseEntity *entity, IRestore &restore, int entityEnd );
#endif

#endif
