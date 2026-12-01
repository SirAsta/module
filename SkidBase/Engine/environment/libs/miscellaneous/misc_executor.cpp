#include "Miscellaneous.hpp"
#include "decompiler_bytecode.hpp"
#include "decompiler_source.hpp"
#include "saveinstance_driver.hpp"

#include <lgc.h>
#include <lstate.h>
#include <lualib.h>
#include <lmem.h>
#include <lobject.h>
#include <luacode.h>
#include <Luau/Bytecode.h>
#include <Luau/Compiler.h>
#include <Engine/execution/execution.hpp>

#include <Windows.h>
#include <shlobj.h>
#include <cstdio>
#include <string>
#include <vector>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <Engine/execution/execution.hpp>
#include <Engine/environment/libs/script/script.hpp>
#include <Engine/environment/libs/http/http.hpp>
#include <Engine/fflags.hpp>
#include <map>
#include <string>
#include <sstream>
#include <lualib.h>
#include <optional>
#include <algorithm>
#include <Windows.h>

#include <chrono>
#include <cstdlib>
#include <cerrno>
#include <cmath>
#include <cctype>
#include <mutex>
#include <stdexcept>

#include <cpr/cpr.h>
#include <Dependencies/nlohmann/json.hpp>
#include <Engine/environment/env.hpp>
#include <Engine/environment/yielding/yielding.hpp>

#include <Support/Utils.hpp>
#include <Support/Globals.hpp>
#include <Engine/execution/execution.hpp>
#include <Engine/environment/yielding/yielding.hpp>
#include <Engine/environment/env.hpp>
#include <Engine/task_scheduler/task_scheduler.hpp>
#include <Engine/fflags.hpp>

namespace Miscellaneous {

    int identifyexecutor(lua_State* L)
    {
        lua_pushstring(L, "SkidBase V2");
        lua_pushstring(L, "12.0");

        return 2;
    }

    int getexecutorname(lua_State* L)
    {
        lua_pushstring(L, "SkidBase V2");

        return 1;
    }

    int getexecutorversion(lua_State* L)
    {
        lua_pushstring(L, "1.0");
        return 1;
    }

    int get_process_identifier(lua_State* L)
    {
        lua_pushinteger(L, static_cast<int>(GetCurrentProcessId()));
        return 1;
    }

    int getgenv(lua_State* L)
    {
        lua_State* exploitThread = Shared::ExploitThread;
        if (!exploitThread || exploitThread == L || exploitThread->global != L->global)
        {
            lua_pushvalue(L, LUA_GLOBALSINDEX);
            return 1;
        }

        lua_rawcheckstack(L, 1);
        luaC_threadbarrier(L);
        luaC_threadbarrier(exploitThread);
        lua_pushvalue(exploitThread, LUA_GLOBALSINDEX);
        lua_xmove(exploitThread, L, 1);

        return 1;
    }

    int gethui(lua_State* L)
    {
        lua_getglobal(L, "game");
        if (!lua_isuserdata(L, -1)) { lua_pop(L, 1); lua_pushnil(L); return 1; }

        lua_getfield(L, -1, "GetService");
        if (!lua_isfunction(L, -1)) { lua_pop(L, 2); lua_pushnil(L); return 1; }

        lua_pushvalue(L, -2);
        lua_pushstring(L, "CoreGui");
        if (lua_pcall(L, 2, 1, 0) != LUA_OK) {
            lua_pop(L, 1);
            lua_pushnil(L);
            return 1;
        }

        if (!lua_isuserdata(L, -1)) { lua_pop(L, 1); lua_pushnil(L); return 1; }
        int coreGuiIdx = lua_gettop(L);

        lua_getfield(L, -1, "FindFirstChildOfClass");
        if (!lua_isfunction(L, -1)) { lua_pop(L, 1); lua_pushnil(L); return 1; }

        lua_pushvalue(L, coreGuiIdx);
        lua_pushstring(L, "ScreenGui");
        if (lua_pcall(L, 2, 1, 0) == LUA_OK && lua_isuserdata(L, -1)) {
            return 1;
        }

        lua_getglobal(L, "Instance");
        lua_getfield(L, -1, "new");
        lua_pushstring(L, "ScreenGui");
        lua_call(L, 1, 1);
        lua_remove(L, -2);

        if (lua_isuserdata(L, -1)) {
            lua_pushvalue(L, -1);
            lua_setfield(L, coreGuiIdx, "Name");
            lua_pushvalue(L, -1);
            lua_setfield(L, coreGuiIdx, "Parent");
            return 1;
        }

        lua_pop(L, 1);
        lua_pushnil(L);
        return 1;
    }
}
