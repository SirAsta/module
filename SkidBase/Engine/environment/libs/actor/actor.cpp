#include "actor.hpp"

#include <lstate.h>
#include <lualib.h>
#include <lgc.h>
#include <lapi.h>
#include <lobject.h>
#include <Windows.h>
#include <string>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <vector>

#include <Engine/environment/env.hpp>
#include <Engine/execution/execution.hpp>
#include <Support/Globals.hpp>
#include <Engine/update.hpp>
#include <Engine/task_scheduler/task_scheduler.hpp>

#include <Engine/environment/libs/http/http.hpp>
#include <Engine/environment/libs/crypt/crypt.hpp>
#include <Engine/environment/libs/input/input.hpp>
#include <Engine/environment/libs/debug/debug.hpp>
#include <Engine/environment/libs/cache/cache.hpp>
#include <Engine/environment/libs/signals/signals.hpp>
#include <Engine/environment/libs/script/script.hpp>
#include <Engine/environment/libs/closures/closures.hpp>
#include <Engine/environment/libs/instance/instance.hpp>
#include <Engine/environment/libs/websocket/websocket.hpp>
#include <Engine/environment/libs/metatable/metatable.hpp>
#include <Engine/environment/libs/filesystem/filesystem.hpp>
#include <Engine/environment/libs/reflection/reflection.hpp>
#include <Engine/environment/libs/miscellaneous/miscellaneous.hpp>
#include <Engine/environment/libs/regex/regex.hpp>
#include <Engine/environment/libs/filedialog/filedialog.hpp>

static inline bool signal_safe_read(const void* address, void* output, size_t size)
{
    if (!address || !output || !size) return false;
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(address, &info, sizeof(info)) || info.State != MEM_COMMIT ||
        (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return false;
    const uintptr_t start = reinterpret_cast<uintptr_t>(address);
    const uintptr_t end = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
    if (start + size < start || start + size > end) return false;
    __try { memcpy(output, address, size); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

namespace Actor
{

    static std::string s_isparallelBytecode;
    static bool s_isparallelBytecodeReady = false;

    static const char* isparallel_wrapper_src = R"LUA(
local parallel_threads = setmetatable({}, { __mode = "k" })

local ok1, _orig_desync = pcall(function()
    return task.desynchronize
end)
local ok2, _orig_sync = pcall(function()
    return task.synchronize
end)

if ok1 and _orig_desync then
    task.desynchronize = function(...)
        _orig_desync(...)
        parallel_threads[coroutine.running()] = true
    end
end

if ok2 and _orig_sync then
    task.synchronize = function(...)
        _orig_sync(...)
        parallel_threads[coroutine.running()] = nil
    end
end

isparallel = function()
    return parallel_threads[coroutine.running()] == true
end
)LUA";

    static void inject_isparallel_wrapper(lua_State* thread, lua_State* L)
    {
        if (!s_isparallelBytecodeReady) return;
        if (luau_load(thread, "=isparallel_init", s_isparallelBytecode.data(), s_isparallelBytecode.size(), NULL) != LUA_OK)
            return;
        task_scheduler::SetProtoCapabilities(clvalue(luaA_toobject(thread, -1))->l.p, &MaxCapabilities);
        lua_resume(thread, L, 0);
        lua_settop(thread, 0);
    }

    int getactors(lua_State* L)
    {
        lua_newtable(L);
        int resultIdx = lua_gettop(L);
        int index = 0;

        lua_getglobal(L, "game");
        if (lua_isnil(L, -1)) { lua_pop(L, 1); return 1; }

        lua_getfield(L, -1, "GetDescendants");
        if (!lua_isfunction(L, -1)) { lua_pop(L, 2); return 1; }

        lua_pushvalue(L, -2);
        if (lua_pcall(L, 1, 1, 0) != LUA_OK) { lua_pop(L, 2); return 1; }
        if (!lua_istable(L, -1)) { lua_pop(L, 2); return 1; }

        int len = (int)lua_objlen(L, -1);
        for (int i = 1; i <= len; i++) {
            lua_rawgeti(L, -1, i);
            if (lua_isuserdata(L, -1)) {
                lua_getfield(L, -1, "ClassName");
                if (lua_isstring(L, -1) && strcmp(lua_tostring(L, -1), "Actor") == 0) {
                    lua_pop(L, 1);
                    lua_pushinteger(L, ++index);
                    lua_insert(L, -2);
                    lua_settable(L, resultIdx);
                }
                else { lua_pop(L, 2); }
            }
            else { lua_pop(L, 1); }
        }
        lua_pop(L, 2);
        return 1;
    }

    int getdeletedactors(lua_State* L)
    {

        Instance::getnilinstances(L);
        const int snapshot = lua_absindex(L, -1);
        lua_newtable(L);
        const int result = lua_absindex(L, -1);
        int output = 0;
        const int length = lua_objlen(L, snapshot);
        for (int index = 1; index <= length; ++index)
        {
            lua_rawgeti(L, snapshot, index);
            lua_pushcfunction(L, [](lua_State* state) -> int {
                lua_getfield(state, 1, "ClassName");
                lua_pushboolean(state, lua_isstring(state, -1) && strcmp(lua_tostring(state, -1), "Actor") == 0);
                return 1;
            }, "detached_actor_type");
            lua_pushvalue(L, -2);
            const bool actor = lua_pcall(L, 1, 1, 0) == LUA_OK && lua_toboolean(L, -1);
            lua_pop(L, 1);
            if (actor) lua_rawseti(L, result, ++output);
            else lua_pop(L, 1);
        }
        return 1;
    }

    void ScanForActorScripts()
    {
        static uint64_t last = 0;
        if (GetTickCount64() - last < 500) return;
        last = GetTickCount64();

        lua_State* L = Shared::RobloxState;
        if (!L) return;
        lua_getglobal(L, "game");
        if (!lua_istable(L, -1)) { lua_pop(L, 1); return; }
        lua_getfield(L, -1, "GetDescendants");
        if (!lua_isfunction(L, -1)) { lua_pop(L, 2); return; }
        lua_pushvalue(L, -2);
        if (lua_pcall(L, 1, 1, 0) != LUA_OK) { lua_pop(L, 2); return; }
        if (!lua_istable(L, -1)) { lua_pop(L, 2); return; }
        int len = (int)lua_objlen(L, -1);
        for (int i = 1; i <= len; i++) {
            lua_rawgeti(L, -1, i);
            if (lua_istable(L, -1)) {
                lua_getfield(L, -1, "Name");
                const char* name = lua_tostring(L, -1);
                lua_getfield(L, -2, "ClassName");
                const char* cls = lua_tostring(L, -1);
                if ((name && strcmp(name, "Actor") == 0) || (cls && strcmp(cls, "Actor") == 0)) {
                    LOGF("ActorScan", "instance name=%s class=%s", name ? name : "?", cls ? cls : "?");
                }
                lua_pop(L, 2);
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 2);
    }

    bool CheckMemory(uintptr_t address)
    {
        if (address < 0x10000 || address > 0x7FFFFFFFFFFF)
            return false;

        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<void*>(address), &mbi, sizeof(mbi)) == 0)
            return false;
        if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
            return false;
        return true;
    }

    bool ReadParallelFlag(uintptr_t actorPtr)
    {
        bool set = false;
        __try
        {
            set = *reinterpret_cast<const uint8_t*>(actorPtr + ParallelFlag) != 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            set = false;
        }
        return set;
    }

    int isparallel(lua_State* L)
    {
        bool parallel = false;

        if (L && L->userdata && L->global)
        {

            const bool isExploit =
                (L == Shared::ExploitThread) ||
                (L == Shared::RobloxState) ||
                (L == L->global->mainthread);

            if (!isExploit && !L->userdata->actor.expired())
            {
                auto locked = L->userdata->actor.lock();
                uintptr_t actorPtr = reinterpret_cast<uintptr_t>(locked.get());
                if (actorPtr && CheckMemory(actorPtr + ParallelFlag))
                    parallel = ReadParallelFlag(actorPtr);
            }
        }

        lua_pushboolean(L, parallel ? 1 : 0);
        return 1;
    }

    static int ForEachActorInstance(lua_State* L, void (*Cb)(void* Instance))
    {
        (void)Cb;
        lua_getglobal(L, "game");
        if (lua_isnil(L, -1)) { lua_pop(L, 1); return 0; }
        lua_getfield(L, -1, "GetDescendants");
        if (!lua_isfunction(L, -1)) { lua_pop(L, 2); return 0; }
        lua_pushvalue(L, -2);
        if (lua_pcall(L, 1, 1, 0) != LUA_OK) { lua_pop(L, 2); return 0; }
        if (!lua_istable(L, -1)) { lua_pop(L, 2); return 0; }
        int len = (int)lua_objlen(L, -1);
        int matches = 0;
        for (int i = 1; i <= len; i++) {
            lua_rawgeti(L, -1, i);
            if (lua_isuserdata(L, -1)) {
                lua_getfield(L, -1, "ClassName");
                if (lua_isstring(L, -1) && strcmp(lua_tostring(L, -1), "Actor") == 0) {
                    void* inst = *reinterpret_cast<void**>(lua_touserdata(L, -2));
                    if (Cb) Cb(inst);
                    matches++;
                }
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 2);
        return matches;
    }

    static int ActorWalk(lua_State* L, int ResultIdx)
    {
        int index = 0;
        const uintptr_t ScriptContext = task_scheduler::GetScriptContext(Shared::LastDataModel);
        (void)ScriptContext;
        struct Ctx { int index; int resultIdx; } ctx{index, ResultIdx};

        return 0;
    }

    int getactorthreads(lua_State* L)
    {

        lua_newtable(L);
        const int resultIdx = lua_gettop(L);
        int index = 0;
        lua_getglobal(L, "game");
        if (!lua_isnil(L, -1)) {
            lua_getfield(L, -1, "GetDescendants");
            if (lua_isfunction(L, -1)) {
                lua_pushvalue(L, -2);
                if (lua_pcall(L, 1, 1, 0) == LUA_OK && lua_istable(L, -1)) {
                    int len = (int)lua_objlen(L, -1);
                    for (int i = 1; i <= len; i++) {
                        lua_rawgeti(L, -1, i);
                        if (lua_isuserdata(L, -1)) {
                            lua_getfield(L, -1, "ClassName");
                            if (lua_isstring(L, -1) && strcmp(lua_tostring(L, -1), "Actor") == 0) {
                                lua_pop(L, 1);
                                lua_pushinteger(L, ++index);
                                lua_insert(L, -2);
                                lua_rawset(L, resultIdx);
                            } else {
                                lua_pop(L, 1);
                                lua_pop(L, 1);
                            }
                        } else {
                            lua_pop(L, 1);
                        }
                    }
                    lua_pop(L, 1);
                }
            }
        }
        lua_settop(L, resultIdx);
        return 1;
    }

    static int get_current_actor(lua_State* L)
    {
        Script::getcallingscript(L);
        if (!lua_isuserdata(L, -1)) { lua_pushnil(L); return 1; }
        lua_pushcfunction(L, [](lua_State* state) -> int {
            lua_getfield(state, 1, "GetActor");
            lua_pushvalue(state, 1);
            lua_call(state, 1, 1);
            return 1;
        }, "current_actor");
        lua_pushvalue(L, -2);
        if (lua_pcall(L, 1, 1, 0) != LUA_OK) { lua_pop(L, 1); lua_pushnil(L); }
        return 1;
    }

    int getactorfromthread(lua_State* L)
    {

        if (lua_isuserdata(L, 1)) { lua_pushvalue(L, 1); return 1; }

        lua_pushnil(L);
        return 1;
    }

    int run_on_actor(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TUSERDATA);
        luaL_checktype(L, 2, LUA_TSTRING);

        lua_getfield(L, 1, "ClassName");
        const auto class_name = std::string_view(lua_tolstring(L, -1, nullptr));
        lua_pop(L, 1);

        if (class_name != "Actor") {
            luaL_argerror(L, 1, "Actor expected");
            return 0;
        }

        const uintptr_t ScriptContext = task_scheduler::GetScriptContext(Shared::LastDataModel);
        if (!ScriptContext)
            luaL_error(L, "run_on_actor: active ScriptContext is unavailable");
        const int actorRef = lua_ref(L, 1);
        const std::string Code = lua_tostring(L, 2);

        lua_remove(L, 2);
        lua_remove(L, 1);
        int Args = lua_gettop(L);

        lua_getglobal(L, "Instance");
        lua_getfield(L, -1, "new");
        lua_pushstring(L, "LocalScript");
        lua_call(L, 1, 1);
        auto LocalScript = *reinterpret_cast<uintptr_t*>(lua_touserdata(L, -1));
        lua_rawgeti(L, LUA_REGISTRYINDEX, actorRef);
        lua_setfield(L, -2, "Parent");
        lua_unref(L, actorRef);
        uintptr_t unused = 0;
        lua_State* ActorState = reinterpret_cast<lua_State*>(
            task_scheduler::GetLuaState(ScriptContext, unused, LocalScript));

        if (!ActorState || !CheckMemory(reinterpret_cast<uintptr_t>(ActorState)) || ActorState->tt != LUA_TTHREAD)
            luaL_error(L, "run_on_actor: Actor has no valid Lua state");

        auto NL = lua_newthread(ActorState);
        const int threadRef = lua_ref(ActorState, -1);
        lua_pop(ActorState, 1);
        task_scheduler::SetThreadCapabilities(NL, 8, MaxCapabilities);
        luaL_sandboxthread(NL);
        lua_settop(NL, 0);

        lua_newtable(NL); lua_setglobal(NL, "_G");
        lua_newtable(NL); lua_setglobal(NL, "shared");
        using namespace module::core::runtime;

        http.register_lib(NL);
        Crypt::register_lib(NL);
        Input::register_lib(NL);
        Debug::register_lib(NL);
        Cache::register_lib(NL);
        Signals::register_lib(NL);
        Script::register_lib(NL);
        Closures::register_lib(NL);
        Instance::register_lib(NL);
        Websocket::register_lib(NL);
        Metatable::register_lib(NL);
        Filesystem::register_lib(NL);
        Reflection::register_lib(NL);
        Miscellaneous::register_lib(NL);
        Regex::register_lib(NL);
        FileDialog::register_lib(NL);

        Runtime->make_global(NL, "get_comm_channel", Actor::get_comm_channel, 0);
        Runtime->make_global(NL, "create_comm_channel", Actor::create_comm_channel, 0);

        std::function<void(lua_State*, lua_State*, int)> deepCopy =
            [&](lua_State* src, lua_State* dst, int idx)
            {
                int absIdx = lua_absindex(src, idx);
                switch (lua_type(src, absIdx))
                {
                case LUA_TTABLE: {
                    lua_newtable(dst);
                    lua_pushnil(src);
                    while (lua_next(src, absIdx)) {
                        deepCopy(src, dst, -2);
                        deepCopy(src, dst, -1);
                        lua_settable(dst, -3);
                        lua_pop(src, 1);
                    }
                    break;
                }
                case LUA_TUSERDATA: {
                    if (strcmp(luaL_typename(src, absIdx), "Instance") == 0)
                        Roblox::Void2(dst, lua_touserdata(src, absIdx));
                    else { lua_pushvalue(src, absIdx); lua_xmove(src, dst, 1); }
                    break;
                }
                case LUA_TSTRING: {
                    size_t len = 0;
                    const char* str = lua_tolstring(src, absIdx, &len);
                    lua_pushlstring(dst, str, len);
                    break;
                }
                case LUA_TNUMBER: lua_pushnumber(dst, lua_tonumber(src, absIdx)); break;
                case LUA_TBOOLEAN: lua_pushboolean(dst, lua_toboolean(src, absIdx)); break;
                case LUA_TNIL: lua_pushnil(dst); break;
                default: lua_pushvalue(src, absIdx); lua_xmove(src, dst, 1); break;
                }
            };

        const std::string WrappedCode = "task = table.clone(task)\n" + std::string(isparallel_wrapper_src) + "\n" + Code;
        std::string Bytecode = Execution::CompileScript(WrappedCode);
        int LoadResult = luau_load(NL, "@Actor", Bytecode.c_str(), Bytecode.size(), 0);
        if (LoadResult == LUA_OK) {
            if (Closure* Cl = clvalue(luaA_toobject(NL, -1)))
                if (Cl && Cl->l.p)
                    task_scheduler::SetProtoCapabilities(Cl->l.p, &MaxCapabilities);
            for (int i{ 1 }; i <= Args; i++)
                deepCopy(L, NL, i);
            lua_getglobal(NL, "task");
            lua_getfield(NL, -1, "defer");
            lua_remove(NL, -2);
            lua_insert(NL, 1);
            const int status = lua_pcall(NL, Args + 1, 0, 0);
            lua_unref(ActorState, threadRef);
            if (status != LUA_OK)
                luaL_error(L, "run_on_actor dispatch failed: %s", lua_tostring(NL, -1));
        }
        else {
            const char* err = lua_tostring(NL, -1);
            lua_unref(ActorState, threadRef);
            lua_pop(NL, 1);
            luaL_error(L, "%s", err);
            return 0;
        }
        return 0;
    }

    int runonactor(lua_State* L) { return run_on_actor(L); }

    struct CommArg {
        enum Type { NIL, BOOLEAN, NUMBER, STRING, USERDATA };
        Type type = NIL;
        bool boolVal = false;
        double numVal = 0;
        std::string strVal;
        void* udPtr = nullptr;
    };

    struct CommChannelData {
        int channelRef;
        int signalRef;
        lua_State* mainL;
    };

    static std::mutex commMutex;
    static std::unordered_map<int, CommChannelData> commIdToData;
    static int nextCommId = 1;

    static void DispatchFire(int commId, lua_State* callingL, int argStart, int nargs)
    {
        CommChannelData channelData;
        {
            std::lock_guard<std::mutex> lock(commMutex);
            auto it = commIdToData.find(commId);
            if (it == commIdToData.end()) return;
            channelData = it->second;
        }

        auto args = std::make_shared<std::vector<CommArg>>();
        for (int i = 0; i < nargs; i++) {
            int idx = argStart + i;
            CommArg arg;
            switch (lua_type(callingL, idx)) {
            case LUA_TNIL:     arg.type = CommArg::NIL; break;
            case LUA_TBOOLEAN: arg.type = CommArg::BOOLEAN; arg.boolVal = lua_toboolean(callingL, idx) != 0; break;
            case LUA_TNUMBER:  arg.type = CommArg::NUMBER; arg.numVal = lua_tonumber(callingL, idx); break;
            case LUA_TSTRING: {
                size_t len = 0;
                const char* s = lua_tolstring(callingL, idx, &len);
                arg.type = CommArg::STRING;
                arg.strVal.assign(s, len);
                break;
            }
            case LUA_TUSERDATA: {
                arg.type = CommArg::USERDATA;
                arg.udPtr = lua_touserdata(callingL, idx);
                break;
            }
            default: arg.type = CommArg::NIL; break;
            }
            args->push_back(arg);
        }

        lua_State* mainL = channelData.mainL;
        int signalRef = channelData.signalRef;

        Shared::YieldQueue.emplace([mainL, signalRef, args]() {
            lua_getref(mainL, signalRef);
            if (!lua_istable(mainL, -1)) { lua_pop(mainL, 1); return; }

            lua_getfield(mainL, -1, "Fire");
            if (!lua_isfunction(mainL, -1)) { lua_pop(mainL, 2); return; }

            lua_insert(mainL, 1);

            for (auto& arg : *args) {
                switch (arg.type) {
                case CommArg::NIL:     lua_pushnil(mainL); break;
                case CommArg::BOOLEAN: lua_pushboolean(mainL, arg.boolVal); break;
                case CommArg::NUMBER:  lua_pushnumber(mainL, arg.numVal); break;
                case CommArg::STRING:  lua_pushlstring(mainL, arg.strVal.data(), (int)arg.strVal.size()); break;
                case CommArg::USERDATA: Roblox::Void2(mainL, arg.udPtr); break;
                }
            }

            lua_call(mainL, (int)args->size() + 1, 0);
            });
    }

    static int comm_fire(lua_State* L)
    {
        int commId = (int)lua_tointeger(L, lua_upvalueindex(1));
        int nargs = lua_gettop(L) - 1;
        if (nargs < 0) nargs = 0;

        DispatchFire(commId, L, 2, nargs);
        return 0;
    }

    int create_comm_channel(lua_State* L)
    {
        int commId;
        {
            std::lock_guard<std::mutex> lock(commMutex);
            commId = nextCommId++;
        }

        lua_newtable(L);
        int objIdx = lua_gettop(L);

        lua_getglobal(L, "Signal");
        if (lua_istable(L, -1)) {
            lua_getfield(L, -1, "new");
            if (lua_isfunction(L, -1)) {
                if (lua_pcall(L, 0, 1, 0) == LUA_OK) {
                    lua_setfield(L, objIdx, "Event");
                }
                else {
                    lua_pop(L, 1);
                    lua_newtable(L);
                    lua_setfield(L, objIdx, "Event");
                }
            }
            else {
                lua_pop(L, 1);
                lua_newtable(L);
                lua_setfield(L, objIdx, "Event");
            }
        }
        else {
            lua_pop(L, 1);
            lua_newtable(L);
            lua_setfield(L, objIdx, "Event");
        }

        lua_getfield(L, objIdx, "Event");
        int signalRef = lua_ref(L, -1);
        lua_pop(L, 1);

        lua_pushvalue(L, objIdx);
        int channelRef = lua_ref(L, -1);
        lua_pop(L, 1);

        {
            std::lock_guard<std::mutex> lock(commMutex);
            commIdToData[commId] = { channelRef, signalRef, L };
        }

        lua_pushinteger(L, commId);
        lua_pushcclosure(L, comm_fire, "CommFire", 1);
        lua_setfield(L, objIdx, "Fire");

        lua_pushinteger(L, commId);
        lua_pushvalue(L, objIdx);
        return 2;
    }

    int get_comm_channel(lua_State* L)
    {
        if (lua_gettop(L) < 1 || lua_isnil(L, 1)) {
            lua_pushnil(L);
            return 1;
        }

        int commId = (int)lua_tointeger(L, 1);

        std::lock_guard<std::mutex> lock(commMutex);
        auto it = commIdToData.find(commId);
        if (it == commIdToData.end()) {
            lua_pushnil(L);
            return 1;
        }

        if (L == it->second.mainL) {
            lua_getref(L, it->second.channelRef);
            return 1;
        }

        lua_newtable(L);

        lua_pushinteger(L, commId);
        lua_pushcclosure(L, comm_fire, "CommFire", 1);
        lua_setfield(L, -2, "Fire");

        return 1;
    }

    void register_lib(lua_State* L)
    {
        Runtime->make_global(L, "getactors", Actor::getactors, funcnameinc++);
        Runtime->make_global(L, "getdeletedactors", Actor::getdeletedactors, funcnameinc++);
        Runtime->make_global(L, "get_current_actor", Actor::get_current_actor, funcnameinc++);
        Runtime->make_global(L, "getactorthreads", Actor::getactorthreads, funcnameinc++);
        Runtime->make_global(L, "getactorfromthread", Actor::getactorfromthread, funcnameinc++);
          Runtime->make_global(L, "isparallel", Actor::isparallel, funcnameinc++);
          Runtime->make_global(L, "checkparallel", Actor::isparallel, funcnameinc++);
        Runtime->make_global(L, "run_on_actor", Actor::run_on_actor, funcnameinc++);
        Runtime->make_global(L, "runonactor", Actor::runonactor, funcnameinc++);
        Runtime->make_global(L, "create_comm_channel", Actor::create_comm_channel, funcnameinc++);
        Runtime->make_global(L, "get_comm_channel", Actor::get_comm_channel, funcnameinc++);
        Runtime->make_global(L, "createcommchannel", Actor::create_comm_channel, funcnameinc++);
        Runtime->make_global(L, "getcommchannel", Actor::get_comm_channel, funcnameinc++);

        static const char* ClientNames[] = {
            "getactors", "getdeletedactors", "run_on_actor", "runonactor", "create_comm_channel",
            "get_comm_channel", "createcommchannel", "getcommchannel",
            "getactorstates", "getactorfromthread", "isparallel", "checkparallel",
        };
        if (Shared::RobloxState)
        {
            for (const char* Name : ClientNames)
            {
                lua_getglobal(L, Name);
                if (!lua_isnil(L, -1))
                {
                    lua_xmove(L, Shared::RobloxState, 1);
                    lua_setglobal(Shared::RobloxState, Name);
                }
                else
                {
                    lua_pop(L, 1);
                }
            }
        }
    }
}
