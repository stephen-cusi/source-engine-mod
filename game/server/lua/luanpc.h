#ifndef LUA_NPC_H
#define LUA_NPC_H

class CAI_BaseNPC;
class CBaseEntity;
void LuaNPCSetUseCaps( CBaseEntity *pEntity, int caps );
bool RegisterLuaNPC( const char *pszClassName );
bool IsLuaEntityFactory( const char *pszClassName );
void ResetLuaNPCFactories();
void LuaNPCStartEngineSchedule( CAI_BaseNPC *pNPC, int scheduleID );
bool LuaNPCShouldMaintainSchedule( CAI_BaseNPC *pNPC );
void LuaNPCTaskComplete( CAI_BaseNPC *pNPC );
void LuaNPCCondition( CAI_BaseNPC *pNPC, int condition );
int LuaNPCTranslateActivity( CAI_BaseNPC *pNPC, int activity );

#endif
