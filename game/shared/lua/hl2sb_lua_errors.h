#ifndef HL2SB_LUA_ERRORS_H
#define HL2SB_LUA_ERRORS_H

struct lua_State;

int HL2SB_CallLuaChunk( lua_State *state, int results );
void HL2SB_DispatchLuaErrorHooks( lua_State *state, const char *message, const char *traceback );
bool HL2SB_ReportLuaStrictIssue( lua_State *state, const char *format, ... ) FMTFUNCTION( 2, 3 );

#endif
