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

namespace Miscellaneous
{
    int getexecutorversion(lua_State* L);
    int get_process_identifier(lua_State* L);
    int getfflagtype(lua_State* L);
    int getobjects(lua_State* L);
    int runonthread(lua_State* L);
    int getoriginalenv(lua_State* L);
    int getobjectreferences(lua_State* L);
}

namespace Miscellaneous::SaveInstanceImpl
{
    int L_OptionsNew(lua_State* L);
}


namespace Miscellaneous {

    void register_lib(lua_State* L)
    {
        LOGF("Miscellaneous", "register_lib: registering getgenv, decompile, saveinstance");
        Runtime->make_global(L, "getgenv", getgenv, Miscellaneous::funcnameinc++);
        Runtime->make_global(L, "decompile", decompile, Miscellaneous::funcnameinc++);

        {
            const std::string bytecode = Execution::CompileScript(SaveInstanceImpl::SnapshotDriver);
            if (luau_load(L, "=SkidBaseV2.saveinstance", bytecode.data(), bytecode.size(), 0) != LUA_OK)
                lua_error(L);
            task_scheduler::SetProtoCapabilities(clvalue(luaA_toobject(L, -1))->l.p, &MaxCapabilities);
            lua_pushcfunction(L, saveinstance, "saveinstance_begin");
            lua_getglobal(L, "task");
            lua_getfield(L, -1, "wait");
            lua_remove(L, -2);
            lua_getglobal(L, "game");
            if (lua_pcall(L, 3, 2, 0) != LUA_OK) lua_error(L);
            Runtime->TrackClosure(clvalue(luaA_toobject(L, -2)));
            Runtime->TrackClosure(clvalue(luaA_toobject(L, -1)));
            lua_pushvalue(L, -2); lua_setglobal(L, "saveinstance");
            lua_pushvalue(L, -2); lua_setglobal(L, "save_instance");
            lua_pushvalue(L, -1); lua_setglobal(L, "saveplace");
            lua_pushvalue(L, -1); lua_setglobal(L, "save_place");
            lua_pop(L, 2);
        }

        LOGF("Miscellaneous", "register_lib: registering SaveInstanceOptions");

        lua_newtable(L);
        lua_pushcfunction(L, SaveInstanceImpl::L_OptionsNew, "SaveInstanceOptions.new");
        lua_setfield(L, -2, "new");
        lua_setglobal(L, "SaveInstanceOptions");

        {
            const char* decompOptsSrc =
                "DecompilerOptions = {}\n"
                "DecompilerOptions.new = function()\n"
                "    return {\n"
                "        ConditionalStructurer = true,\n"
                "        DoBlockInsertionThreshold = 0,\n"
                "        SmartVariableRenamer = true,\n"
                "        FunctionDeclarations = true,\n"
                "        GuardClauses = true,\n"
                "    }\n"
                "end\n"
                "DecompilerFormatter = {}\n"
                "DecompilerFormatter.new = function()\n"
                "    return { IndentWidth = 4, UseTabs = false }\n"
                "end\n";
            LOGF("Miscellaneous", "register_lib: compiling DecompilerOptions");
            auto bc = Execution::CompileScript(decompOptsSrc);
            LOGF("Miscellaneous", "register_lib: DecompilerOptions bytecode=%zu bytes", bc.size());
            int loadStatus = luau_load(L, "=DecompilerOptions", bc.data(), bc.size(), 0);
            if (loadStatus == LUA_OK)
            {
                int callStatus = lua_pcall(L, 0, 0, 0);
                if (callStatus != LUA_OK)
                {
                    const char* err = lua_tostring(L, -1);
                    LOGF("Miscellaneous", "register_lib: DecompilerOptions pcall failed (%d): %s", callStatus, err ? err : "unknown");
                    lua_pop(L, 1);
                }
                else
                {
                    LOGF("Miscellaneous", "register_lib: DecompilerOptions initialized OK");
                }
            }
            else
            {
                const char* err = lua_tostring(L, -1);
                LOGF("Miscellaneous", "register_lib: DecompilerOptions luau_load failed (%d): %s", loadStatus, err ? err : "unknown");
                lua_pop(L, 1);
            }
        }

        Runtime->make_global(L, "identifyexecutor", identifyexecutor, Miscellaneous::funcnameinc++);
        Runtime->make_global(L, "getexecutorname", getexecutorname, Miscellaneous::funcnameinc++);
        Runtime->make_global(L, "getexecutorversion", getexecutorversion, Miscellaneous::funcnameinc++);
        Runtime->make_global(L, "get_process_identifier", get_process_identifier, Miscellaneous::funcnameinc++);
        Runtime->make_aliases(L, setthreadidentity, Miscellaneous::funcnameinc, { "setthreadidentity", "set_thread_identity", "setidentity", ("setthreadcontext") });
        Runtime->make_aliases(L, getthreadidentity, Miscellaneous::funcnameinc, { "getthreadidentity", "get_thread_identity", "getidentity", ("getthreadcontext") });
        Runtime->make_global(L, "setfpscap", setfpscap, Miscellaneous::funcnameinc++);
        Runtime->make_global(L, "getfpscap", getfpscap, Miscellaneous::funcnameinc++);
        Runtime->make_global(L, "setfflag", setfflag, Miscellaneous::funcnameinc++);
        Runtime->make_global(L, "getfflag", getfflag, Miscellaneous::funcnameinc++);
        Runtime->make_aliases(L, getfflagtype, Miscellaneous::funcnameinc, { "getfflagtype", ("getfastflagtype") });
        Runtime->make_global(L, "GetObjects", GetObjects, Miscellaneous::funcnameinc++);
        Runtime->make_global(L, "getobjects", getobjects, Miscellaneous::funcnameinc++);
        Runtime->make_aliases(L, queueonteleport, Miscellaneous::funcnameinc, { "queueonteleport", "queue_on_teleport", ("queueteleport") });
     Runtime->make_aliases(L, clearteleportqueue, Miscellaneous::funcnameinc, { "clearteleportqueue", "clear_teleport_queue", ("clearqueueonteleport") });
       Runtime->make_aliases(L, gethui, Miscellaneous::funcnameinc, { "gethui", "get_hidden_ui", ("get_hidden_gui") });

        Runtime->make_global(L, "runonthread",        runonthread,        Miscellaneous::funcnameinc++);
        Runtime->make_global(L, "getoriginalenv",     getoriginalenv,     Miscellaneous::funcnameinc++);
        Runtime->make_global(L, "getobjectreferences",getobjectreferences,Miscellaneous::funcnameinc++);

        {
            const char* src =
                "MessageBox = {}\n"
                "MessageBox.new = function(text, caption, flags)\n"
                "    return messagebox(tostring(text), tostring(caption or ''), flags or 0)\n"
                "end\n";
            auto bc = Execution::CompileScript(src);
            if (luau_load(L, "=MessageBox", bc.data(), bc.size(), 0) == LUA_OK)
                lua_pcall(L, 0, 0, 0);
            else
                lua_pop(L, 1);
        }

        {
            const char* src =
                "DirectoryWatcher = {}\n"
                "DirectoryWatcher.new = function(path)\n"
                "    local self = { _path = path, _seen = {} }\n"
                "    if isfolder and isfolder(tostring(path)) then\n"
                "        for _, f in ipairs(listfiles and listfiles(tostring(path)) or {}) do\n"
                "            self._seen[f] = true\n"
                "        end\n"
                "    end\n"
                "    function self:GetChanges()\n"
                "        local changes = {}\n"
                "        if not (listfiles and isfolder) then return changes end\n"
                "        local ok, files = pcall(listfiles, tostring(self._path))\n"
                "        if not ok then return changes end\n"
                "        for _, f in ipairs(files) do\n"
                "            if not self._seen[f] then\n"
                "                self._seen[f] = true\n"
                "                table.insert(changes, f)\n"
                "            end\n"
                "        end\n"
                "        return changes\n"
                "    end\n"
                "    return self\n"
                "end\n";
            auto bc = Execution::CompileScript(src);
            if (luau_load(L, "=DirectoryWatcher", bc.data(), bc.size(), 0) == LUA_OK)
                lua_pcall(L, 0, 0, 0);
            else
                lua_pop(L, 1);
        }
    }
}
