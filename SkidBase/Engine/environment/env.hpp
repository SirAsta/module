#pragma once

#include <string>
#include <vector>
#include <lstate.h>
#include <lualib.h>
#include <luacode.h>
#include <Support/Globals.hpp>

class ShellAPI {
public:
	int func_id_counter = 0;
	std::vector<Closure*> function_array;

	void TrackClosure(Closure* c);

	void make_global(lua_State* LuaState, const char* name, lua_CFunction func, int id);

	void make_table_function(lua_State* LuaState, const char* name, lua_CFunction func, int id);

	void make_aliases(lua_State* LuaState, lua_CFunction func, int id, std::initializer_list<const char*> aliases);

	void initalizeEnvironment(lua_State* LuaState);

	int ImportClientGlobals(lua_State* LuaState, LuaTable* Source);

	void ResetState();
};

extern ShellAPI* Runtime;

void SyncClientLuauFlags();
