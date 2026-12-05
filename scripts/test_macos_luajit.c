#include <stdio.h>
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"

int main(void)
{
    static const char check[] =
        "assert(jit.os == 'OSX' and jit.arch == 'arm64' and jit.status())\n"
        "jit.opt.start('hotloop=2', 'hotexit=2')\n"
        "local exits = 0\n"
        "local function onexit() exits = exits + 1 end\n"
        "jit.attach(onexit, 'texit')\n"
        "local function sum(n)\n"
        "  local total = 0\n"
        "  for i = 1, n do total = total + i end\n"
        "  return total\n"
        "end\n"
        "assert(sum(10000) == 50005000)\n"
        "local code = assert(jit.util.tracemc(1), 'missing compiled trace')\n"
        "assert(#code > 0 and sum(12000) == 72006000)\n"
        "jit.attach(onexit)\n"
        "assert(exits > 0, 'no native trace exit observed')\n"
        "assert(not pcall(function() error('protected call test') end))\n"
        "local ffi = require('ffi')\n"
        "ffi.cdef[[\n"
        "  int snprintf(char *, size_t, const char *, ...);\n"
        "  typedef int (*compare_fn)(const void *, const void *);\n"
        "  void qsort(void *, size_t, size_t, compare_fn);\n"
        "]]\n"
        "local buf = ffi.new('char[32]')\n"
        "ffi.C.snprintf(buf, 32, '%d', ffi.new('int', 42))\n"
        "assert(ffi.string(buf) == '42')\n"
        "local values = ffi.new('int[3]', {3, 1, 2})\n"
        "local compare = ffi.cast('compare_fn', function(a, b)\n"
        "  return ffi.cast('const int *', a)[0] - ffi.cast('const int *', b)[0]\n"
        "end)\n"
        "ffi.C.qsort(values, 3, ffi.sizeof('int'), compare)\n"
        "assert(values[0] == 1 and values[1] == 2 and values[2] == 3)\n"
        "compare:free()\n";

    lua_State *state = luaL_newstate();
    if (!state)
        return 1;
    luaL_openlibs(state);
    int status = luaL_dostring(state, check);
    if (status)
        fprintf(stderr, "%s\n", lua_tostring(state, -1));
    lua_close(state);
    if (!status)
        puts("macOS ARM64 LuaJIT trace and FFI checks passed");
    return status != 0;
}
