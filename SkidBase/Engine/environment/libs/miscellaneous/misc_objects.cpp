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

    int GetObjects(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TUSERDATA);
        luaL_checktype(L, 2, LUA_TSTRING);

        lua_getglobal(L, "game");
        lua_getfield(L, -1, "GetService");
        if (!lua_isfunction(L, -1))
        {
            lua_pop(L, 2);
            luaL_error(L, "game:GetService is unavailable");
            return 0;
        }
        lua_pushvalue(L, -2);
        lua_pushstring(L, "InsertService");
        if (lua_pcall(L, 2, 1, 0) != LUA_OK)
        {
            const char* err = lua_tostring(L, -1);
            char message[512];
            strncpy_s(message, err ? err : "failed to get InsertService", _TRUNCATE);
            luaL_error(L, "%s", message);
            return 0;
        }
        lua_remove(L, -2);

        lua_getfield(L, -1, "LoadLocalAsset");
        if (!lua_isfunction(L, -1))
        {
            lua_pop(L, 2);
            luaL_error(L, "InsertService:LoadLocalAsset is unavailable");
            return 0;
        }

        lua_pushvalue(L, -2);
        lua_pushvalue(L, 2);
        if (lua_pcall(L, 2, 1, NULL) != LUA_OK)
        {
            const char* err = lua_tostring(L, -1);
            char message[512];
            strncpy_s(message, err ? err : "LoadLocalAsset failed", _TRUNCATE);
            luaL_error(L, "%s", message);
            return 0;
        }

        if (lua_type(L, -1) == LUA_TSTRING)
            luaL_error(L, lua_tostring(L, -1));

        lua_createtable(L, 1, NULL);
        lua_pushvalue(L, -2);
        lua_rawseti(L, -2, 1);

        lua_remove(L, -3);
        lua_remove(L, -2);

        return 1;
    }

    int getobjects(lua_State* L)
    {
        if (lua_type(L, 1) == LUA_TNUMBER)
        {
            const std::string url = "rbxassetid://" + std::to_string(static_cast<long long>(lua_tonumber(L, 1)));
            lua_pushlstring(L, url.data(), url.size());
            lua_replace(L, 1);
        }
        if (lua_type(L, 1) == LUA_TSTRING)
        {
            lua_getglobal(L, "game");
            lua_insert(L, 1);
        }
        return GetObjects(L);
    }

    int getobjectreferences(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TUSERDATA);
        void* arg = lua_touserdata(L, 1);
        lua_newtable(L);

        struct Ctx { lua_State* L; void* arg; int idx; };
        Ctx ctx { L, arg, 1 };

        const auto oldThreshold = L->global->GCthreshold;
        L->global->GCthreshold = SIZE_MAX;

        luaM_visitgco(L, &ctx, [](void* vctx, lua_Page*, GCObject* obj) -> bool {
            if (obj->gch.tt != LUA_TUSERDATA) return false;
            auto* c = static_cast<Ctx*>(vctx);
            if (isdead(c->L->global, obj)) return false;
            Udata* u = (Udata*)obj;
            void* ptr = (void*)(u + 1);
            if (ptr != c->arg)
            {
                c->L->top->value.gc = obj;
                c->L->top->tt = LUA_TUSERDATA;
                incr_top(c->L);
                lua_rawseti(c->L, -2, c->idx++);
            }
            return false;
        });

        L->global->GCthreshold = oldThreshold;
        return 1;
    }

    int queueonteleport(lua_State* L)
    {
        size_t length = 0;
        const char* code = luaL_checklstring(L, 1, &length);
        std::lock_guard<std::mutex> lock(Shared::TeleportQueueMutex);
        Shared::TeleportQueue.emplace_back(code, length);
        return 0;
    }

    int clearteleportqueue(lua_State*)
    {
        std::lock_guard<std::mutex> lock(Shared::TeleportQueueMutex);
        Shared::TeleportQueue.clear();
        return 0;
    }
}
