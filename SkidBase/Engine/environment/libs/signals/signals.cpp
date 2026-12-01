#include <Engine/environment/libs/signals/signals.hpp>
#include "custom_signal.hpp"
#include <Engine/execution/execution.hpp>
#include <Engine/task_scheduler/task_scheduler.hpp>
#include <Engine/environment/env.hpp>

#include <lapi.h>
#include <lobject.h>
#include <ldo.h>
#include <lgc.h>

#include <Support/Utils.hpp>
#include <Support/Globals.hpp>
#include <Engine/environment/libs/closures/closures.hpp>
#include <Engine/update.hpp>
#include <Support/Log.hpp>

#include <mutex>
#include <unordered_set>

template <typename T>
__forceinline static bool IsPtrValid(T value)
{
    const void* ptr = reinterpret_cast<const void*>(value);
    MEMORY_BASIC_INFORMATION buffer{};
    SIZE_T read = VirtualQuery(ptr, &buffer, sizeof(buffer));
    if (read == 0 || read != sizeof(buffer))
        return false;
    if (buffer.RegionSize < sizeof(T))
        return false;
    if ((buffer.State & MEM_FREE) == MEM_FREE)
        return false;
    const DWORD valid_prot = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
        PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if ((buffer.Protect & valid_prot) != 0)
        return true;
    if ((buffer.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0)
        return false;
    return true;
}

inline bool signal_safe_read(const void* address, void* output, size_t size)
{
    if (!address || !output || !size)
        return false;
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(address, &info, sizeof(info)) || info.State != MEM_COMMIT ||
        (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return false;
    const uintptr_t start = reinterpret_cast<uintptr_t>(address);
    const uintptr_t end = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
    if (start + size < start || start + size > end)
        return false;
    __try
    {
        memcpy(output, address, size);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

inline bool signal_safe_write(void* address, const void* value, size_t size)
{
    MEMORY_BASIC_INFORMATION info{};
    if (!address || !value || !VirtualQuery(address, &info, sizeof(info)) ||
        info.State != MEM_COMMIT || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return false;
    __try
    {
        memcpy(address, value, size);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

static bool TryReadPtr(uintptr_t address, uintptr_t* out) noexcept
{
    if (!address || !out)
        return false;
    __try
    {
        *out = *reinterpret_cast<const uintptr_t*>(address);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

namespace ConnOffsets {
    namespace Connection = Offsets::signal_offsets::connection;
    namespace SlotWrapper = Offsets::signal_offsets::slot_wrapper;

    constexpr uintptr_t weak_object_ref_legacy = 0x48;
}

static std::uintptr_t read_weak_object_field(std::uintptr_t slot_wrapper) {
    if (!slot_wrapper || !IsPtrValid(slot_wrapper)) return 0;

    for (const uintptr_t candidate : {
        ConnOffsets::SlotWrapper::weak_object_ref,
            ConnOffsets::SlotWrapper::weak_object_ref_fallback,
            ConnOffsets::weak_object_ref_legacy }) {
        std::uintptr_t ptr = 0;
        if (signal_safe_read(reinterpret_cast<void*>(slot_wrapper + candidate), &ptr, sizeof(ptr))) {
            if (ptr && IsPtrValid(ptr)) return ptr;
        }
    }

    return 0;
}

struct connection_struct {
    std::uintptr_t connection;
    std::uintptr_t oldEnabled;
    bool IsValid;
    bool ForeignState;
};

struct CachedConnectionTable {
    int ref;
    uint64_t generation;
};

namespace Signals {
    std::unordered_map<uintptr_t, std::vector<TrackedConnection>> TrackedConnectionsBySignal;
    std::unordered_map<uintptr_t, TrackedConnection> TrackedConnectionsByConn;
    std::mutex RenderStepMutex;
    std::vector<RenderStepBinding> RenderStepBindings;
    std::vector<RenderStepBinding2> RenderStepBindings2;
}

inline std::unordered_map<std::uintptr_t, CachedConnectionTable> g_connection_cache;
inline std::unordered_set<std::uintptr_t> g_fired_connections;

inline std::unordered_set<std::uintptr_t> g_disconnected_connections;
inline uint64_t g_disconnected_generation = 0;

static bool connection_is_disconnected(std::uintptr_t connection)
{
    const uint64_t generation = Shared::StateGeneration.load();
    if (generation != g_disconnected_generation)
    {
        g_disconnected_connections.clear();
        g_disconnected_generation = generation;
        return false;
    }
    return g_disconnected_connections.count(connection) > 0;
}

static std::uintptr_t get_weak_object_via_chain(std::uintptr_t signalPtr) {
    std::uintptr_t val0 = 0;
    if (!signal_safe_read(reinterpret_cast<void*>(signalPtr + 0x68), &val0, sizeof(val0)))
        return 0;
    if (!val0 || !IsPtrValid(val0)) return 0;

    std::uintptr_t val1 = 0;
    if (!signal_safe_read(reinterpret_cast<void*>(val0 + 8), &val1, sizeof(val1)))
        return 0;
    if (!val1 || !IsPtrValid(val1)) return 0;

    return read_weak_object_field(val1);
}

static std::uintptr_t get_weak_object_ptr(std::uintptr_t signalPtr) {
    std::uintptr_t slot_wrapper = 0;
    if (!signal_safe_read(reinterpret_cast<void*>(signalPtr + ConnOffsets::Connection::slot_wrapper), &slot_wrapper, sizeof(slot_wrapper)))
        return 0;
    if (!slot_wrapper) return 0;

    std::uintptr_t slot_wrapper_self = 0;
    signal_safe_read(reinterpret_cast<void*>(signalPtr + ConnOffsets::Connection::slot_wrapper_self), &slot_wrapper_self, sizeof(slot_wrapper_self));

    const bool is_self = slot_wrapper_self && IsPtrValid(slot_wrapper_self) &&
        (slot_wrapper == (slot_wrapper_self + 0x18));

    if (!is_self)
        return get_weak_object_via_chain(signalPtr);

    if (const auto direct = read_weak_object_field(slot_wrapper))
        return direct;

    return get_weak_object_via_chain(signalPtr);
}

static lua_State* get_connection_thread(std::uintptr_t weak_obj) {
    lua_State* thread = nullptr;
    if (!signal_safe_read(reinterpret_cast<void*>(weak_obj + ConnOffsets::SlotWrapper::thread), &thread, sizeof(thread)))
        return nullptr;
    if (!thread || !IsPtrValid(reinterpret_cast<uintptr_t>(thread)))
        return nullptr;

    uint8_t tt = 0;
    if (!signal_safe_read(&thread->tt, &tt, sizeof(tt)) || tt != LUA_TTHREAD)
        return nullptr;

    return thread;
}

inline std::unordered_map<std::uintptr_t, int> g_slot_function_ref_cache;
inline std::unordered_set<std::uintptr_t> g_slot_sweep_failed;

static Closure* get_connection_function(std::uintptr_t weak_obj) {
    lua_State* thread = get_connection_thread(weak_obj);
    if (!thread) return nullptr;

    auto try_get_closure = [&](int ref) -> Closure* {
        if (ref <= 0) return nullptr;
        lua_getref(thread, ref);
        if (lua_isfunction(thread, -1)) {
            auto cl = clvalue(luaA_toobject(thread, -1));
            lua_pop(thread, 1);
            return cl;
        }
        lua_pop(thread, 1);
        return nullptr;
        };

    std::int32_t function_id = 0;
    if (signal_safe_read(reinterpret_cast<void*>(weak_obj + ConnOffsets::SlotWrapper::function_id), &function_id, sizeof(function_id))) {
        if (auto cl = try_get_closure(function_id)) {
            g_slot_function_ref_cache[weak_obj] = function_id;
            return cl;
        }
    }

    if (g_slot_sweep_failed.count(weak_obj))
        return nullptr;

    g_slot_sweep_failed.insert(weak_obj);
    return nullptr;
}

static connection_struct* get_con_from_table(lua_State* L, int idx) {
    lua_rawgetfield(L, idx, "Object");
    if (!lua_islightuserdata(L, -1)) {
        lua_pop(L, 1);
        return nullptr;
    }
    auto* con = reinterpret_cast<connection_struct*>(lua_tolightuserdata(L, -1));
    lua_pop(L, 1);
    return con;
}

static bool con_enabled(connection_struct* con) {
    if (!con || !con->connection) return false;
    std::uintptr_t val = 0;
    signal_safe_read(reinterpret_cast<void*>(con->connection + ConnOffsets::Connection::enabled), &val, sizeof(val));
    return val > 0;
}

static void set_enabled(connection_struct* con, uintptr_t value) {
    if (!con || !con->connection) return;
    signal_safe_write(reinterpret_cast<void*>(con->connection + ConnOffsets::Connection::enabled), &value, sizeof(value));
}

static int conn_noop(lua_State* L) { return 0; }

static bool connection_once_state(uintptr_t connection, bool retire = false) {
    uintptr_t slot = 0;
    uint8_t once = 0, fired = 0;
    if (!signal_safe_read(reinterpret_cast<void*>(connection + ConnOffsets::Connection::slot_wrapper), &slot, sizeof(slot)) ||
        !slot || !signal_safe_read(reinterpret_cast<void*>(slot + ClientOffsets::Signal::SignalSlot::isOnce), &once, sizeof(once)) || once != 1)
        return false;
    if (retire) {
        fired = 1;
        signal_safe_write(reinterpret_cast<void*>(slot + ClientOffsets::Signal::SignalSlot::onceFired), &fired, sizeof(fired));
    }
    else {
        signal_safe_read(reinterpret_cast<void*>(slot + ClientOffsets::Signal::SignalSlot::onceFired), &fired, sizeof(fired));
    }
    return fired == 1;
}

static void spawn_signal_callback(lua_State* L, int callbackIndex, int argumentStart, int argumentCount) {
    callbackIndex = lua_absindex(L, callbackIndex);
    argumentStart = lua_absindex(L, argumentStart);
    const int top = lua_gettop(L);
    luaL_checkstack(L, argumentCount + 6, "signal callback arguments");

    if (lua_isfunction(L, callbackIndex)) {
        lua_State* callback = lua_newthread(L);
        lua_pushvalue(L, callbackIndex);
        lua_xmove(L, callback, 1);
        callbackIndex = lua_absindex(L, -1);
    }
    lua_getglobal(L, "task");
    lua_getfield(L, -1, "spawn");
    lua_remove(L, -2);
    lua_pushvalue(L, callbackIndex);
    for (int i = 0; i < argumentCount; ++i)
        lua_pushvalue(L, argumentStart + i);

    lua_call(L, argumentCount + 1, 0);
    lua_settop(L, top);
}

static int conn_fire(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    auto* con = get_con_from_table(L, 1);
    if (!con || !con->connection || !con->IsValid) return 0;

    const auto weak_ref = get_weak_object_ptr(con->connection);
    Closure* function = nullptr;
    if (weak_ref) {
        lua_State* thread = get_connection_thread(weak_ref);
        const bool foreign = thread
            ? (thread->global->mainthread != L->global->mainthread)
            : false;
        if (foreign) return 0;
        function = get_connection_function(weak_ref);
    }

    if (function && function->tt == LUA_TFUNCTION) {
        const int argc = lua_gettop(L) - 1;
        if (connection_once_state(con->connection, true)) {
            set_enabled(con, 0);
            con->IsValid = false;
        }
        setclvalue(L, L->top, function);
        incr_top(L);
        spawn_signal_callback(L, -1, 2, argc);
        g_fired_connections.insert(con->connection);
        return 0;
    }

    int ref = LUA_NOREF;
    lua_rawgetfield(L, 1, "_TFR");
    if (lua_isnumber(L, -1)) {
        ref = (int)lua_tonumber(L, -1);
    }
    lua_pop(L, 1);

    if (ref == LUA_NOREF && con && con->connection) {
        auto found = Signals::TrackedConnectionsByConn.find(con->connection);
        if (found != Signals::TrackedConnectionsByConn.end()) {
            ref = found->second.FunctionRef;
        }
    }

    if (ref != LUA_NOREF) {
        const int argc = lua_gettop(L) - 1;
        lua_getref(L, ref);
        if (lua_isfunction(L, -1)) {
            spawn_signal_callback(L, -1, 2, argc);
            g_fired_connections.insert(con->connection);
            return 0;
        }
        lua_pop(L, 1);
    }
    return 0;
}

static int conn_defer(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    auto* con = get_con_from_table(L, 1);
    if (!con || !con->connection) return 0;

    const auto weak_ref = get_weak_object_ptr(con->connection);
    if (!weak_ref) return 0;

    const auto function = get_connection_function(weak_ref);
    if (!function || function->tt != LUA_TFUNCTION) return 0;

    lua_remove(L, 1);
    const int argc = lua_gettop(L);

    lua_getglobal(L, "task");
    lua_getfield(L, -1, "defer");
    lua_remove(L, -2);

    setclvalue(L, L->top, function);
    incr_top(L);

    for (int i = 1; i <= argc; ++i)
        lua_pushvalue(L, i);

    lua_call(L, argc + 1, 0);
    return 0;
}

static int conn_disable(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    auto* con = get_con_from_table(L, 1);
    if (con && con->connection) set_enabled(con, 0);
    return 0;
}

static int conn_disconnect(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    auto* con = get_con_from_table(L, 1);
    if (!con || !con->connection) return 0;
    set_enabled(con, 0);
    con->IsValid = false;

    connection_is_disconnected(0);
    g_disconnected_connections.insert(con->connection);
    const auto cached = g_connection_cache.find(con->connection);
    if (cached != g_connection_cache.end()) {
        if (cached->second.generation == Shared::StateGeneration.load() && cached->second.ref > 0)
            lua_unref(L, cached->second.ref);
        g_connection_cache.erase(cached);
    }
    return 0;
}

static int conn_enable(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    auto* con = get_con_from_table(L, 1);
    if (con && con->connection) set_enabled(con, con->oldEnabled ? con->oldEnabled : 1);
    return 0;
}

static lua_State* get_wait_thread(std::uintptr_t signalPtr) {
    uintptr_t slot_wrapper_self = 0;
    signal_safe_read(reinterpret_cast<void*>(signalPtr + ConnOffsets::Connection::slot_wrapper_self), &slot_wrapper_self, sizeof(slot_wrapper_self));
    if (!slot_wrapper_self || !IsPtrValid(slot_wrapper_self)) return nullptr;

    uintptr_t container = 0;
    if (!signal_safe_read(reinterpret_cast<void*>(slot_wrapper_self + 0x50), &container, sizeof(container)))
        return nullptr;
    if (!container || !IsPtrValid(container)) return nullptr;

    lua_State* thread = nullptr;
    if (!signal_safe_read(reinterpret_cast<void*>(container + 0x28), &thread, sizeof(thread)))
        return nullptr;
    if (!thread || !IsPtrValid(reinterpret_cast<uintptr_t>(thread))) return nullptr;

    uint8_t tt = 0;
    if (!signal_safe_read(&thread->tt, &tt, sizeof(tt)) || tt != LUA_TTHREAD)
        return nullptr;

    global_State* g = nullptr;
    if (!signal_safe_read(&thread->global, &g, sizeof(g)) || !g)
        return nullptr;

    return thread;
}

static int connection_index(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    luaL_checktype(L, 2, LUA_TSTRING);

    const char* key = lua_tostring(L, 2);
    auto* con = get_con_from_table(L, 1);

    if (con && con->connection && !con->IsValid) {
        if (strcmp(key, "Enabled") == 0 ||
            strcmp(key, "LuaConnection") == 0) {
            lua_pushboolean(L, false);
            return 1;
        }
        if (strcmp(key, "ForeignState") == 0) {
            lua_pushboolean(L, con->ForeignState);
            return 1;
        }
        if (strcmp(key, "Function") == 0 ||
            strcmp(key, "Thread") == 0) {
            lua_pushnil(L);
            return 1;
        }
        lua_pushcfunction(L, conn_noop, "conn_noop");
        return 1;
    }

    if (!con || !con->connection) {
        if (strcmp(key, "Enabled") == 0 || strcmp(key, "ForeignState") == 0 ||
            strcmp(key, "LuaConnection") == 0) {
            lua_pushboolean(L, false);
            return 1;
        }
        if (strcmp(key, "Function") == 0 || strcmp(key, "Thread") == 0) {
            lua_pushnil(L);
            return 1;
        }
        lua_pushcfunction(L, conn_noop, "conn_noop");
        return 1;
    }

    if (strcmp(key, "Enabled") == 0) {
        lua_pushboolean(L, con_enabled(con));
        return 1;
    }
    if (strcmp(key, "Disable") == 0) {
        lua_pushcfunction(L, conn_disable, "Connection.Disable");
        return 1;
    }
    if (strcmp(key, "Disconnect") == 0) {
        lua_pushcfunction(L, conn_disconnect, "Connection.Disconnect");
        return 1;
    }
    if (strcmp(key, "Enable") == 0) {
        lua_pushcfunction(L, conn_enable, "Connection.Enable");
        return 1;
    }
    if (strcmp(key, "Fire") == 0) {
        lua_pushcfunction(L, conn_fire, "Connection.Fire");
        return 1;
    }
    if (strcmp(key, "Defer") == 0) {
        lua_pushcfunction(L, conn_defer, "Connection.Defer");
        return 1;
    }

    const auto weak_ref = get_weak_object_ptr(con->connection);
    lua_State* nativeThread = weak_ref ? get_connection_thread(weak_ref) : nullptr;

    Closure* nativeFunction = nullptr;
    bool nativeFunctionResolved = false;
    auto native_function = [&]() -> Closure* {
        if (!nativeFunctionResolved) {
            nativeFunctionResolved = true;
            if (weak_ref)
                nativeFunction = get_connection_function(weak_ref);
        }
        return nativeFunction;
        };

    int trackedFuncRef = LUA_NOREF;
    int trackedThreadRef = LUA_NOREF;
    lua_rawgetfield(L, 1, "_TFR");
    if (lua_isnumber(L, -1)) trackedFuncRef = (int)lua_tonumber(L, -1);
    lua_pop(L, 1);
    lua_rawgetfield(L, 1, "_TTR");
    if (lua_isnumber(L, -1)) trackedThreadRef = (int)lua_tonumber(L, -1);
    lua_pop(L, 1);

    if (trackedFuncRef == LUA_NOREF && con && con->connection) {
        auto found = Signals::TrackedConnectionsByConn.find(con->connection);
        if (found != Signals::TrackedConnectionsByConn.end()) {
            trackedFuncRef = found->second.FunctionRef;
            trackedThreadRef = found->second.ThreadRef;
        }
    }

    if (nativeThread) {
        global_State* nativeGlobal = nullptr;
        global_State* currentGlobal = nullptr;
        signal_safe_read(&nativeThread->global, &nativeGlobal, sizeof(nativeGlobal));
        signal_safe_read(&L->global, &currentGlobal, sizeof(currentGlobal));
        con->ForeignState = (nativeGlobal && currentGlobal && nativeGlobal != currentGlobal);
    }
    else {
        con->ForeignState = false;
    }

    auto is_lua_connection = [&]() -> bool {
        Closure* fn = native_function();

        if (fn && fn->tt == LUA_TFUNCTION && !fn->isC)
            return true;

        if (get_wait_thread(con->connection))
            return true;

        if (trackedFuncRef != LUA_NOREF) {
            lua_getref(L, trackedFuncRef);
            const bool tracked = lua_type(L, -1) == LUA_TFUNCTION;
            lua_pop(L, 1);
            if (tracked)
                return true;
        }

        return false;
        };

    if (strcmp(key, "ForeignState") == 0) {
        lua_pushboolean(L, con->ForeignState);
    }
    else if (strcmp(key, "LuaConnection") == 0) {
        lua_pushboolean(L, is_lua_connection());
    }
    else if (strcmp(key, "Function") == 0) {
        if (con->ForeignState) {
            lua_pushnil(L);
            return 1;
        }
        Closure* fn = native_function();
        if (fn && fn->tt == LUA_TFUNCTION) {
            setclvalue(L, L->top, fn);
            incr_top(L);
        }
        else if (trackedFuncRef != LUA_NOREF) {
            lua_getref(L, trackedFuncRef);
        }
        else {
            lua_pushnil(L);
        }
    }
    else if (strcmp(key, "Thread") == 0) {
        lua_State* thread = nativeThread;

        if (!thread || thread->tt != LUA_TTHREAD)
            thread = get_wait_thread(con->connection);

        if (thread && thread->tt == LUA_TTHREAD) {
            global_State* nativeGlobal = nullptr;
            global_State* currentGlobal = nullptr;
            signal_safe_read(&thread->global, &nativeGlobal, sizeof(nativeGlobal));
            signal_safe_read(&L->global, &currentGlobal, sizeof(currentGlobal));
            if (nativeGlobal == currentGlobal) {
                setthvalue(L, L->top, thread);
                incr_top(L);
            }
            else {
                lua_pushnil(L);
            }
        }
        else if (trackedThreadRef != LUA_NOREF) {
            lua_getref(L, trackedThreadRef);
            if (!lua_isthread(L, -1)) {
                lua_pop(L, 1);
                lua_pushnil(L);
            }
        }
        else {
            lua_pushnil(L);
        }
    }
    else {
        lua_pushnil(L);
    }

    return 1;
}

static int connection_newindex(lua_State* L) {
    return 0;
}

static int push_connection_mt(lua_State* L, uintptr_t signalPtr) {
    auto* conn = static_cast<connection_struct*>(lua_newuserdata(L, sizeof(connection_struct)));
    lua_ref(L, -1);
    lua_pop(L, 1);

    conn->connection = signalPtr;

    std::uintptr_t enabled_val = 0;
    signal_safe_read(reinterpret_cast<void*>(signalPtr + ConnOffsets::Connection::enabled), &enabled_val, sizeof(enabled_val));
    conn->oldEnabled = enabled_val;
    conn->IsValid = true;
    conn->ForeignState = false;

    lua_newtable(L);
    lua_pushlightuserdata(L, conn);
    lua_setfield(L, -2, "Object");

    lua_getfield(L, LUA_REGISTRYINDEX, "connection_signal_object");
    lua_setmetatable(L, -2);

    return 1;
}

static int push_connection_mt_safe(lua_State* L, uintptr_t signalPtr) {
    int (* const body)(lua_State*, uintptr_t) = push_connection_mt;
    __try {
        return body(L, signalPtr);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

namespace Signals {

    uintptr_t GetSignalIdentity(lua_State* L, int index)
    {
        uintptr_t userdata = reinterpret_cast<uintptr_t>(lua_touserdata(L, index));
        uintptr_t dummy = 0;
        if (!userdata || !signal_safe_read(reinterpret_cast<void*>(userdata), &dummy, sizeof(dummy)))
            return 0;

        uintptr_t signal = 0;
        signal_safe_read(reinterpret_cast<void*>(userdata + 16), &signal, sizeof(signal));

        if (!signal)
            signal_safe_read(reinterpret_cast<void*>(userdata), &signal, sizeof(signal));

        return signal;
    }

    void TrackConnection(lua_State* L, int signalIndex, uintptr_t conn_ptr, int funcRef)
    {
        if (!L || !conn_ptr || funcRef == -2)
            return;
        const uintptr_t identity = GetSignalIdentity(L, signalIndex);

        lua_pushthread(L);
        const int threadRef = lua_ref(L, -1);
        lua_pop(L, 1);

        TrackedConnection tc = {
            funcRef,
            threadRef,
            Shared::StateGeneration.load()
        };

        uintptr_t internal_conn = reinterpret_cast<connection_struct*>(conn_ptr)->connection;
        tc.Internal = internal_conn;
        TrackedConnectionsByConn[internal_conn] = tc;

        if (identity) {
            TrackedConnectionsBySignal[identity].push_back(tc);
        }
    }

    static int tracked_fire_connection(lua_State* ls)
    {
        if (lua_gettop(ls) >= 1 && lua_istable(ls, 1))
            lua_remove(ls, 1);

        const int nargs = lua_gettop(ls);

        lua_pushvalue(ls, lua_upvalueindex(1));
        if (lua_isfunction(ls, -1))
        {
            spawn_signal_callback(ls, -1, 1, nargs);
        }
        lua_pop(ls, 1);

        return 0;
    }

    static int tracked_defer_connection(lua_State* ls)
    {
        if (lua_gettop(ls) >= 1 && lua_istable(ls, 1))
            lua_remove(ls, 1);

        const auto nargs = lua_gettop(ls);

        lua_getglobal(ls, "task");
        lua_getfield(ls, -1, "defer");
        lua_remove(ls, -2);

        lua_pushvalue(ls, lua_upvalueindex(1));
        if (!lua_isfunction(ls, -1))
            return 0;

        lua_insert(ls, 1);
        lua_insert(ls, 1);

        if (lua_pcall(ls, nargs + 1, 1, 0) != LUA_OK)
            luaL_error(ls, "Error in defer_connection: %s", lua_tostring(ls, -1));

        return 1;
    }

    void PushTrackedConnections(lua_State* L, int signalIndex)
    {
        const uintptr_t identity = GetSignalIdentity(L, signalIndex);
        const uint64_t generation = Shared::StateGeneration.load();
        lua_newtable(L);
        int outputIndex = 1;

        const auto found = TrackedConnectionsBySignal.find(identity);
        if (found == TrackedConnectionsBySignal.end())
            return;
        for (const TrackedConnection& connection : found->second)
        {
            if (connection.Generation != generation)
                continue;
            if (connection_is_disconnected(connection.Internal))
                continue;

            lua_newtable(L);
            lua_pushboolean(L, true);
            lua_setfield(L, -2, "Enabled");
            lua_pushboolean(L, false);
            lua_setfield(L, -2, "ForeignState");
            lua_pushboolean(L, true);
            lua_setfield(L, -2, "LuaConnection");

            lua_getref(L, connection.FunctionRef);
            lua_setfield(L, -2, "Function");
            lua_getref(L, connection.ThreadRef);
            lua_setfield(L, -2, "Thread");

            lua_getref(L, connection.FunctionRef);
            lua_pushcclosure(L, tracked_fire_connection, "Connection.Fire", 1);
            lua_setfield(L, -2, "Fire");
            lua_getref(L, connection.FunctionRef);
            lua_pushcclosure(L, tracked_defer_connection, "Connection.Defer", 1);
            lua_setfield(L, -2, "Defer");

            lua_pushcfunction(L, conn_noop, "Connection.Disable");
            lua_setfield(L, -2, "Disable");
            lua_pushcfunction(L, conn_noop, "Connection.Enable");
            lua_setfield(L, -2, "Enable");
            lua_pushcfunction(L, conn_noop, "Connection.Disconnect");
            lua_setfield(L, -2, "Disconnect");

            lua_rawseti(L, -2, outputIndex++);
        }
    }

    void checkIsA(lua_State* L, const char* idk) {
        lua_getfield(L, 1, "IsA");
        lua_pushvalue(L, 1);
        lua_pushstring(L, idk);
        lua_call(L, 2, 1);
    }

    int fireproximityprompt(lua_State* L)
    {

        luaL_checktype(L, 1, LUA_TUSERDATA);

        lua_getglobal(L, "typeof");
        lua_pushvalue(L, 1);
        lua_call(L, 1, 1);
        const bool inst = (strcmp(lua_tolstring(L, -1, 0), "Instance") == 0);
        lua_pop(L, 1);

        if (!inst)
            luaL_argerror(L, 1, "Expected an Instance");

        lua_getfield(L, 1, "IsA");
        lua_pushvalue(L, 1);
        lua_pushstring(L, "ProximityPrompt");
        lua_call(L, 2, 1);
        const bool expected = lua_toboolean(L, -1);
        lua_pop(L, 1);

        if (!expected)
            luaL_argerror(L, 1, "Expected a ProximityPrompt");

        Roblox::FireProximityPrompt(*reinterpret_cast<std::uintptr_t*>(lua_touserdata(L, 1)));
        return 0;
    }

    int fireclickdetector(lua_State* L)
    {

        luaL_checktype(L, 1, LUA_TUSERDATA);

        auto FireDistance = luaL_optnumber(L, 2, 0);
        auto EventName = luaL_optstring(L, 3, "MouseClick");

        lua_getglobal(L, "game");
        lua_getfield(L, -1, "GetService");
        lua_insert(L, -2);
        lua_pushstring(L, "Players");
        lua_pcall(L, 2, 1, 0);
        lua_getfield(L, -1, "LocalPlayer");

        if (strcmp(EventName, "MouseClick") == 0)
        {
            Roblox::FireMouseClick(*static_cast<void**>(lua_touserdata(L, 1)), FireDistance, *static_cast<void**>(lua_touserdata(L, -1)));
        }
        else if (strcmp(EventName, "RightMouseClick") == 0)
        {
            Roblox::FireRightMouseClick(*static_cast<void**>(lua_touserdata(L, 1)), FireDistance, *static_cast<void**>(lua_touserdata(L, -1)));
        }
        else if (strcmp(EventName, "MouseHoverEnter") == 0)
        {
            Roblox::FireMouseHover(*static_cast<void**>(lua_touserdata(L, 1)), *static_cast<void**>(lua_touserdata(L, -1)));
        }
        else if (strcmp(EventName, "MouseHoverLeave") == 0)
        {
            Roblox::FireMouseHoverLeave(*static_cast<void**>(lua_touserdata(L, 1)), *static_cast<void**>(lua_touserdata(L, -1)));
        }

        return 0;
    }

    struct WalkResult {
        uintptr_t connections[256];
        int count;
    };

    static WalkResult walk_connections_safe(uintptr_t sentinelBase) {
        WalkResult result = {};
        result.count = 0;
        uintptr_t regionBase = 0;
        uintptr_t regionEnd = 0;
        __try {
            uintptr_t cur = *reinterpret_cast<uintptr_t*>(sentinelBase + ConnOffsets::Connection::next);
            while (cur && cur != sentinelBase && result.count < 256) {
                if (cur < regionBase ||
                    cur + ConnOffsets::Connection::next + sizeof(uintptr_t) > regionEnd) {
                    MEMORY_BASIC_INFORMATION info{};
                    if (!VirtualQuery(reinterpret_cast<void*>(cur), &info, sizeof(info)) ||
                        info.State != MEM_COMMIT ||
                        (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
                        break;
                    regionBase = reinterpret_cast<uintptr_t>(info.BaseAddress);
                    regionEnd = regionBase + info.RegionSize;
                    if (cur + ConnOffsets::Connection::next + sizeof(uintptr_t) > regionEnd)
                        break;
                }

                result.connections[result.count++] = cur;
                cur = *reinterpret_cast<uintptr_t*>(cur + ConnOffsets::Connection::next);
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        return result;
    }

    static uintptr_t resolve_signal_base(uintptr_t ud, int kind) {
        uintptr_t a = 0, b = 0;
        switch (kind) {
        case 0: signal_safe_read(reinterpret_cast<void*>(ud), &a, sizeof(a)); return a;
        case 1: signal_safe_read(reinterpret_cast<void*>(ud + 0x10), &a, sizeof(a)); return a;
        case 2: signal_safe_read(reinterpret_cast<void*>(ud + 0x18), &a, sizeof(a)); return a;
        case 3: signal_safe_read(reinterpret_cast<void*>(ud + 0x08), &a, sizeof(a)); return a;
        case 4:
            signal_safe_read(reinterpret_cast<void*>(ud + 0x10), &a, sizeof(a));
            if (a) signal_safe_read(reinterpret_cast<void*>(a), &b, sizeof(b));
            return b;
        case 5:
            signal_safe_read(reinterpret_cast<void*>(ud), &a, sizeof(a));
            if (a) signal_safe_read(reinterpret_cast<void*>(a + 0x08), &b, sizeof(b));
            return b;
        case 6:
            signal_safe_read(reinterpret_cast<void*>(ud), &a, sizeof(a));
            if (a) signal_safe_read(reinterpret_cast<void*>(a + 0x10), &b, sizeof(b));
            return b;
        case 7:
            signal_safe_read(reinterpret_cast<void*>(ud + 0x10), &a, sizeof(a));
            if (a) signal_safe_read(reinterpret_cast<void*>(a + 0x08), &b, sizeof(b));
            return b;
        case 8:
            signal_safe_read(reinterpret_cast<void*>(ud + 0x10), &a, sizeof(a));
            if (a) signal_safe_read(reinterpret_cast<void*>(a + 0x10), &b, sizeof(b));
            return b;
        }
        return 0;
    }

    static WalkResult walk_connections_fast(uintptr_t head) {
        WalkResult result = {};
        result.count = 0;
        uintptr_t regionBase = 0;
        uintptr_t regionEnd = 0;
        __try {
            uintptr_t cur = head;
            while (cur && result.count < 256) {
                if (cur < regionBase || cur + ConnOffsets::Connection::next + sizeof(uintptr_t) > regionEnd) {
                    MEMORY_BASIC_INFORMATION mbi{};
                    if (!VirtualQuery(reinterpret_cast<void*>(cur), &mbi, sizeof(mbi)) ||
                        mbi.State != MEM_COMMIT ||
                        (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
                        break;
                    regionBase = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
                    regionEnd = regionBase + mbi.RegionSize;
                    if (cur + ConnOffsets::Connection::next + sizeof(uintptr_t) > regionEnd)
                        break;
                }
                result.connections[result.count++] = cur;
                cur = *reinterpret_cast<uintptr_t*>(cur + ConnOffsets::Connection::next);
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        return result;
    }

    struct SignalHeadLocation {
        int baseKind = -1;
        uintptr_t offset = 0;
        int attempts = 0;
        bool valid = false;
    };
    static const int kSignalBaseKinds = 9;
    static const int kMaxCalibrationAttempts = 4;
    inline SignalHeadLocation g_signalHead;

    struct HeadCandidate {
        int kind;
        uintptr_t offset;
    };

    static int collect_head_candidates(uintptr_t ud, uintptr_t sentinelBase, HeadCandidate* out, int maxOut) {
        int count = 0;
        for (int kind = 0; kind < kSignalBaseKinds && count < maxOut; kind++) {
            const uintptr_t base = resolve_signal_base(ud, kind);
            if (!base) continue;
            for (uintptr_t off = 0; off < 0x200 && count < maxOut; off += sizeof(uintptr_t)) {
                uintptr_t value = 0;
                if (!signal_safe_read(reinterpret_cast<void*>(base + off), &value, sizeof(value)))
                    break;
                if (value == sentinelBase)
                    out[count++] = { kind, off };
            }
        }
        return count;
    }

    static void finalize_head_calibration(uintptr_t ud, const HeadCandidate* candidates, int candidateCount,
        uintptr_t prevHead, int walkedCount) {
        int verified = 0;
        int verifiedKind = -1;
        uintptr_t verifiedOffset = 0;
        for (int i = 0; i < candidateCount; i++) {
            const uintptr_t base = resolve_signal_base(ud, candidates[i].kind);
            if (!base) continue;
            uintptr_t slot = 0;
            if (!signal_safe_read(reinterpret_cast<void*>(base + candidates[i].offset), &slot, sizeof(slot)))
                continue;
            if (slot != prevHead)
                continue;
            if (walk_connections_fast(slot).count != walkedCount)
                continue;
            verified++;
            verifiedKind = candidates[i].kind;
            verifiedOffset = candidates[i].offset;
        }
        if (verified == 1) {
            g_signalHead.baseKind = verifiedKind;
            g_signalHead.offset = verifiedOffset;
            g_signalHead.valid = true;
        }
    }

    struct SehWalkOutput {
        WalkResult walked;
        bool ok;
    };

    static __declspec(noinline) SehWalkOutput seh_walk_fast(lua_State* L) {
        SehWalkOutput out{};
        out.ok = false;
        __try {
            if (g_signalHead.valid) {
                const uintptr_t ud = reinterpret_cast<uintptr_t>(lua_touserdata(L, 1));
                const uintptr_t base = resolve_signal_base(ud, g_signalHead.baseKind);
                uintptr_t head = 0;
                if (base &&
                    signal_safe_read(reinterpret_cast<void*>(base + g_signalHead.offset), &head, sizeof(head)) &&
                    (!head || IsPtrValid(head)))
                {
                    out.walked = walk_connections_fast(head);
                    out.ok = true;
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            out.ok = false;
        }
        return out;
    }

    static __declspec(noinline) SehWalkOutput seh_walk_safe(lua_State* L, uintptr_t sentinelUD) {
        SehWalkOutput out{};
        out.ok = false;
        __try {
            std::uintptr_t sentinelBase = 0;
            signal_safe_read(reinterpret_cast<const void*>(sentinelUD), &sentinelBase, sizeof(sentinelBase));
            if (sentinelBase && IsPtrValid(sentinelBase)) {
                out.walked = walk_connections_safe(sentinelBase);
                out.ok = true;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            out.ok = false;
        }
        return out;
    }

    int getconnectionsV2(lua_State* L)
    {

        luaL_checktype(L, 1, LUA_TUSERDATA);

        const char* typeName = luaL_typename(L, 1);
        if (strcmp(typeName, "RBXScriptSignal") != 0)
            luaL_typeerror(L, 1, "RBXScriptSignal");

        g_slot_sweep_failed.clear();

        const uint64_t generation = Shared::StateGeneration.load();

        SehWalkOutput walkResult = seh_walk_fast(L);

        if (!walkResult.ok)
        {
            lua_getfield(L, 1, "Connect");
            lua_pushvalue(L, 1);
            lua_pushcfunction(L, conn_noop, "getconn_stub");

            if (lua_pcall(L, 2, 1, 0) != 0) {
                lua_pop(L, 1);
                lua_newtable(L);
                return 1;
            }

            const auto sentinelUD = lua_touserdata(L, -1);
            if (!sentinelUD) {
                lua_pop(L, 1);
                PushTrackedConnections(L, 1);
                return 1;
            }

            SehWalkOutput safeResult = seh_walk_safe(L, reinterpret_cast<uintptr_t>(sentinelUD));
            if (!safeResult.ok) {
                lua_getfield(L, -1, "Disconnect");
                lua_insert(L, -2);
                lua_pcall(L, 1, 0, 0);
                PushTrackedConnections(L, 1);
                return 1;
            }
            walkResult = safeResult;

            const bool canCalibrate = !g_signalHead.valid && g_signalHead.attempts < kMaxCalibrationAttempts;
            uintptr_t prevHead = 0;
            HeadCandidate candidates[16];
            int candidateCount = 0;

            std::uintptr_t sentinelBase = 0;
            signal_safe_read(sentinelUD, &sentinelBase, sizeof(sentinelBase));

            if (canCalibrate && sentinelBase) {
                g_signalHead.attempts++;
                signal_safe_read(reinterpret_cast<void*>(sentinelBase + ConnOffsets::Connection::next), &prevHead, sizeof(prevHead));
                candidateCount = collect_head_candidates(
                    reinterpret_cast<uintptr_t>(lua_touserdata(L, 1)), sentinelBase, candidates, 16);
            }

            lua_getfield(L, -1, "Disconnect");
            lua_insert(L, -2);
            lua_pcall(L, 1, 0, 0);

            if (canCalibrate && candidateCount > 0) {
                finalize_head_calibration(
                    reinterpret_cast<uintptr_t>(lua_touserdata(L, 1)), candidates, candidateCount,
                    prevHead, walkResult.walked.count);
            }
        }

        lua_createtable(L, walkResult.walked.count, 0);
        int count = 1;

        for (int i = 0; i < walkResult.walked.count; i++) {
            const uintptr_t signal = walkResult.walked.connections[i];
            if (connection_once_state(signal)) continue;
            if (connection_is_disconnected(signal)) continue;

            bool pushed = false;
            const auto cached = g_connection_cache.find(signal);
            if (cached != g_connection_cache.end()) {
                if (cached->second.generation == generation && cached->second.ref > 0) {
                    lua_getref(L, cached->second.ref);
                    if (lua_istable(L, -1)) {
                        pushed = true;
                    }
                    else {
                        lua_pop(L, 1);
                        lua_unref(L, cached->second.ref);
                        g_connection_cache.erase(cached);
                    }
                }
                else {
                    g_connection_cache.erase(cached);
                }
            }

            if (!pushed) {
                if (!push_connection_mt_safe(L, signal))
                    continue;
                const int ref = lua_ref(L, -1);
                g_connection_cache[signal] = { ref, generation };
            }

            const auto tracked = TrackedConnectionsByConn.find(signal);
            if (tracked != TrackedConnectionsByConn.end() && tracked->second.Generation == generation) {
                lua_pushnumber(L, tracked->second.FunctionRef);
                lua_rawsetfield(L, -2, "_TFR");
                lua_pushnumber(L, tracked->second.ThreadRef);
                lua_rawsetfield(L, -2, "_TTR");
            }

            lua_rawseti(L, -2, count++);
        }

        if (count == 1) {
            lua_pop(L, 1);
            PushTrackedConnections(L, 1);
        }

        return 1;
    }

    int getconnections(lua_State* L)
    {

        luaL_checktype(L, 1, LUA_TUSERDATA);
        if (strcmp(luaL_typename(L, 1), "RBXScriptSignal") != 0)
            luaL_typeerror(L, 1, "RBXScriptSignal");

        g_slot_sweep_failed.clear();

        const uint64_t generation = Shared::StateGeneration.load();

        lua_getfield(L, 1, "Connect");
        if (!lua_isfunction(L, -1)) {
            lua_pop(L, 1);
            luaL_error(L, "Signal does not have 'Connect' method");
        }

        lua_pushvalue(L, 1);
        lua_pushcfunction(L, conn_noop, "getconnections_sentinel");
        if (lua_pcall(L, 2, 1, 0) != LUA_OK) {
            const char* err = lua_tostring(L, -1);
            luaL_error(L, "%s", err ? err : "Connect failed");
        }

        void* ud = lua_touserdata(L, -1);
        if (!ud) {
            lua_pop(L, 1);
            luaL_error(L, "Connect did not return a valid connection object");
        }

        uintptr_t sentinel = 0;
        if (lua_type(L, -1) == LUA_TLIGHTUSERDATA)
            sentinel = reinterpret_cast<uintptr_t>(ud);
        else
            signal_safe_read(ud, &sentinel, sizeof(sentinel));

        if (!sentinel) {
            lua_getfield(L, -1, "Disconnect");
            if (lua_isfunction(L, -1)) {
                lua_pushvalue(L, -2);
                lua_pcall(L, 1, 0, 0);
            }
            else {
                lua_pop(L, 2);
            }
            lua_newtable(L);
            return 1;
        }

        WalkResult walked = walk_connections_safe(sentinel);

        lua_getfield(L, -1, "Disconnect");
        if (lua_isfunction(L, -1)) {
            lua_insert(L, -2);
            if (lua_pcall(L, 1, 0, 0) != LUA_OK)
                lua_pop(L, 1);
        }
        else {
            lua_pop(L, 2);
        }

        lua_createtable(L, walked.count, 0);
        int index = 1;
        for (int i = 0; i < walked.count; ++i) {
            const uintptr_t node = walked.connections[i];
            if (!node)
                continue;

            bool pushed = false;
            auto cached = g_connection_cache.find(node);
            if (cached != g_connection_cache.end()) {
                if (cached->second.generation == generation && cached->second.ref > 0) {
                    lua_getref(L, cached->second.ref);
                    if (lua_istable(L, -1)) {
                        pushed = true;
                    }
                    else {
                        lua_pop(L, 1);
                        lua_unref(L, cached->second.ref);
                        g_connection_cache.erase(cached);
                    }
                }
                else {
                    g_connection_cache.erase(cached);
                }
            }

            if (!pushed) {
                if (!push_connection_mt_safe(L, node))
                    continue;
                const int ref = lua_ref(L, -1);
                g_connection_cache[node] = { ref, generation };
            }

            lua_rawseti(L, -2, index++);
        }

        return 1;
    }

    struct CrossStateCopy
    {
        std::unordered_map<const void*, int> tableRefs;
        std::vector<int> refs;
    };

    static bool copy_signal_value(lua_State* from, int index, lua_State* to,
        CrossStateCopy& copy, int depth = 0)
    {
        index = lua_absindex(from, index);

        switch (lua_type(from, index))
        {
        case LUA_TNIL:
            lua_pushnil(to);
            return true;
        case LUA_TBOOLEAN:
            lua_pushboolean(to, lua_toboolean(from, index));
            return true;
        case LUA_TNUMBER:
            lua_pushnumber(to, lua_tonumber(from, index));
            return true;
        case LUA_TINTEGER:
            lua_pushinteger(to, lua_tointeger(from, index));
            return true;
        case LUA_TVECTOR:
        {
            const float* value = lua_tovector(from, index);
#if LUA_VECTOR_SIZE == 4
            lua_pushvector(to, value[0], value[1], value[2], value[3]);
#else
            lua_pushvector(to, value[0], value[1], value[2]);
#endif
            return true;
        }
        case LUA_TSTRING:
        {
            size_t length = 0;
            const char* value = lua_tolstring(from, index, &length);
            lua_pushlstring(to, value, length);
            return true;
        }
        case LUA_TBUFFER:
        {
            size_t length = 0;
            const void* value = lua_tobuffer(from, index, &length);
            void* result = lua_newbuffer(to, length);
            if (length)
                memcpy(result, value, length);
            return true;
        }
        case LUA_TUSERDATA:
            if (strcmp(luaL_typename(from, index), "Instance") == 0)
            {
                Roblox::PushInstance(to, lua_touserdata(from, index));
                return !lua_isnil(to, -1);
            }
            lua_pushnil(to);
            return false;
        case LUA_TTABLE:
        {
            if (depth >= 32)
            {
                lua_pushnil(to);
                return false;
            }

            const void* identity = lua_topointer(from, index);
            const auto existing = copy.tableRefs.find(identity);
            if (existing != copy.tableRefs.end())
            {
                lua_getref(to, existing->second);
                return true;
            }

            lua_newtable(to);
            const int destination = lua_gettop(to);
            const int ref = lua_ref(to, destination);
            copy.tableRefs.emplace(identity, ref);
            copy.refs.push_back(ref);

            lua_pushnil(from);
            while (lua_next(from, index) != 0)
            {
                const int valueIndex = lua_gettop(from);
                const int keyIndex = valueIndex - 1;
                copy_signal_value(from, keyIndex, to, copy, depth + 1);
                copy_signal_value(from, valueIndex, to, copy, depth + 1);
                lua_settable(to, destination);
                lua_pop(from, 1);
            }
            return true;
        }
        default:
            lua_pushnil(to);
            return false;
        }
    }

    static void release_cross_state_refs(lua_State* state, CrossStateCopy& copy)
    {
        for (const int ref : copy.refs)
            lua_unref(state, ref);
    }

    static bool is_foreign_state(lua_State* source, lua_State* target)
    {
        if (!source || !target)
            return false;

        global_State* sourceGlobal = nullptr;
        global_State* targetGlobal = nullptr;
        return signal_safe_read(&source->global, &sourceGlobal, sizeof(sourceGlobal)) &&
            signal_safe_read(&target->global, &targetGlobal, sizeof(targetGlobal)) &&
            sourceGlobal && targetGlobal && sourceGlobal != targetGlobal;
    }

    static bool fire_foreign_function(lua_State* source, lua_State* owner,
        Closure* function, int firstArg, int argCount)
    {
        if (!owner || !function || function->tt != LUA_TFUNCTION)
            return false;

        const int ownerTop = lua_gettop(owner);
        lua_State* callback = lua_newthread(owner);
        if (!callback)
            return false;

        setclvalue(callback, callback->top, function);
        incr_top(callback);

        CrossStateCopy copy;
        for (int i = 0; i < argCount; ++i)
            copy_signal_value(source, firstArg + i, callback, copy);

        const int status = lua_resume(callback, owner, argCount);
        if (status != LUA_OK && status != LUA_YIELD)
        {
            const char* error = lua_tostring(callback, -1);
            Roblox::Print(3, "Foreign signal callback error: %s",
                error ? error : "unknown error");
        }

        release_cross_state_refs(callback, copy);
        lua_settop(owner, ownerTop);
        return status == LUA_OK || status == LUA_YIELD;
    }

    static bool resume_foreign_wait(lua_State* source, lua_State* waiting,
        int firstArg, int argCount)
    {
        if (!waiting || lua_status(waiting) != LUA_YIELD)
            return false;

        CrossStateCopy copy;
        for (int i = 0; i < argCount; ++i)
            copy_signal_value(source, firstArg + i, waiting, copy);

        lua_State* parent = waiting->global ? waiting->global->mainthread : nullptr;
        const int status = lua_resume(waiting, parent, argCount);
        if (status != LUA_OK && status != LUA_YIELD)
        {
            const char* error = lua_tostring(waiting, -1);
            Roblox::Print(3, "Foreign signal wait error: %s",
                error ? error : "unknown error");
        }

        release_cross_state_refs(waiting, copy);
        return status == LUA_OK || status == LUA_YIELD;
    }

    int firesignal(lua_State* L)
    {

        luaL_checktype(L, 1, LUA_TUSERDATA);
        if (strcmp(luaL_typename(L, 1), "RBXScriptSignal") != 0)
            luaL_typeerror(L, 1, "RBXScriptSignal");

        const int argCount = lua_gettop(L);

        getconnections(L);
        const int conns_idx = lua_gettop(L);

        if (!lua_istable(L, conns_idx)) {
            lua_pop(L, 1);
            return 0;
        }

        int fired = 0;
        lua_pushnil(L);
        while (lua_next(L, conns_idx)) {
            auto* con = lua_istable(L, -1) ? get_con_from_table(L, -1) : nullptr;
            if (con && con->connection)
            {
                lua_State* waiting = get_wait_thread(con->connection);
                if (waiting && waiting != L && lua_status(waiting) == LUA_YIELD)
                {
                    set_enabled(con, 0);
                    con->IsValid = false;

                    bool resumed = false;
                    if (is_foreign_state(L, waiting))
                    {
                        resumed = resume_foreign_wait(
                            L, waiting, 2, argCount - 1);
                    }
                    else
                    {
                        setthvalue(L, L->top, waiting);
                        incr_top(L);
                        spawn_signal_callback(L, -1, 2, argCount - 1);
                        lua_pop(L, 1);
                        resumed = true;
                    }

                    if (resumed)
                    {
                        g_fired_connections.insert(con->connection);
                        fired++;
                    }
                    lua_pop(L, 1);
                    continue;
                }

                const uintptr_t weakRef = get_weak_object_ptr(con->connection);
                lua_State* owner = weakRef ? get_connection_thread(weakRef) : nullptr;
                Closure* function = weakRef ? get_connection_function(weakRef) : nullptr;

                if (owner && function && is_foreign_state(L, owner))
                {
                    if (fire_foreign_function(L, owner, function, 2, argCount - 1))
                    {
                        g_fired_connections.insert(con->connection);
                        fired++;
                    }
                    lua_pop(L, 1);
                    continue;
                }
            }

            lua_getfield(L, -1, "Function");
            bool hasFunction = !lua_isnil(L, -1) && lua_isfunction(L, -1);
            lua_pop(L, 1);

            if (hasFunction) {
                lua_getfield(L, -1, "Fire");
                if (lua_isfunction(L, -1)) {
                    lua_pushvalue(L, -2);
                    for (int i = 2; i <= argCount; i++)
                        lua_pushvalue(L, i);
                    lua_pcall(L, argCount, 0, 0);
                    fired++;
                }
                else {
                    lua_pop(L, 1);
                }
            }
            else {
                lua_getfield(L, -1, "Thread");
                if (lua_isthread(L, -1)) {
                    lua_State* co = lua_tothread(L, -1);
                    if (co && co != L && lua_status(co) == LUA_YIELD) {
                        for (int i = 2; i <= argCount; i++) {
                            lua_pushvalue(L, i);
                            lua_xmove(L, co, 1);
                        }
                        lua_resume(co, L, argCount - 1);
                        fired++;
                    }
                }
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }

        lua_pop(L, 1);
        return 0;
    }

    int getconnection(lua_State* L)
    {

        luaL_checktype(L, 1, LUA_TUSERDATA);
        const int index = luaL_checkinteger(L, 2);
        if (index < 1)
        {
            lua_pushnil(L);
            return 1;
        }

        getconnections(L);
        lua_rawgeti(L, -1, index);
        lua_remove(L, -2);
        return 1;
    }

    int setproximitypromptduration(lua_State* L)
    {

        if (!lua_isuserdata(L, 1) || !lua_isnumber(L, 2))
            return 0;

        lua_getfield(L, 1, "ClassName");
        const char* cn = lua_isstring(L, -1) ? lua_tostring(L, -1) : nullptr;
        lua_pop(L, 1);

        if (!cn || strcmp(cn, "ProximityPrompt") != 0)
            return 0;

        double duration = lua_tonumber(L, 2);
        lua_pushnumber(L, duration);
        lua_setfield(L, 1, "HoldDuration");

        return 0;
    }

    int getproximitypromptduration(lua_State* L)
    {

        if (!lua_isuserdata(L, 1)) {
            lua_pushnumber(L, 0);
            return 1;
        }

        lua_getfield(L, 1, "ClassName");
        const char* cn = lua_isstring(L, -1) ? lua_tostring(L, -1) : nullptr;
        lua_pop(L, 1);

        if (!cn || strcmp(cn, "ProximityPrompt") != 0) {
            lua_pushnumber(L, 0);
            return 1;
        }

        lua_getfield(L, 1, "HoldDuration");
        if (!lua_isnumber(L, -1)) {
            lua_pop(L, 1);
            lua_pushnumber(L, 0);
            return 1;
        }

        return 1;
    }

    namespace Roadblocks
    {
        struct YieldState
        {
            uintptr_t State;
            uintptr_t TimeUsed;
            uintptr_t Useless;
        };

        struct YieldingLuaThread
        {
            char Pad0[0x28];
            lua_State* L;
        };

        enum class GameLoadedState : int32_t
        {
            Uninitialized = 0,
            Loading = 15,
            Loaded = 31,
        };

        enum MessageType {
            Output = 0,
            Info = 1,
            Warning = 2,
            Error = 3
        };

        struct TypeHolder
        {
            void(*construct)(const char*, char*);
            void(*moveConstruct)(char*, char*);
            void(*destruct)(char*);
        };

        struct RobloxType
        {
            uintptr_t* virtualTable;
            std::string* name;
            uintptr_t paddingZero[4];
            int typeIdentifier;
            uintptr_t paddingOne[2];
        };

        struct Variant
        {
            struct Storage
            {
                const TypeHolder* holder;
                const char data[64];
            };

            const RobloxType* type;
            Storage value;
        };

        enum class EventTargetInclusion : int32_t
        {
            OnlyTarget = 0,
            ExcludeTarget = 1
        };

        inline constexpr auto only_target = EventTargetInclusion::OnlyTarget;

        struct SystemAddress
        {
            struct PeerIdentifier
            {
                unsigned int peerIdentifier;
            };

            PeerIdentifier remoteIdentifier;
        };

        struct RemoteEventInvocationTargetOptions
        {
            const SystemAddress* target;
            EventTargetInclusion isExcludeTarget;
        };
    }

    inline bool IsPointerValid(const void* ptr, size_t size = 1)
    {
        if (!ptr) return false;
        MEMORY_BASIC_INFORMATION buffer{};
        SIZE_T read = VirtualQuery(ptr, &buffer, sizeof(buffer));
        if (read != sizeof(buffer)) return false;
        if (buffer.State != MEM_COMMIT) return false;
        if ((buffer.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return false;
        const DWORD valid_prot = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
            PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        if ((buffer.Protect & valid_prot) == 0) return false;
        const uintptr_t region_start = reinterpret_cast<uintptr_t>(buffer.BaseAddress);
        const uintptr_t region_end = region_start + buffer.RegionSize;
        const uintptr_t ptr_value = reinterpret_cast<uintptr_t>(ptr);
        return ptr_value >= region_start && ptr_value + size <= region_end;
    }

    inline bool IsPointerValid(uintptr_t address, size_t size = 1)
    {
        return IsPointerValid(reinterpret_cast<const void*>(address), size);
    }

    static bool read_instance_class_name(uintptr_t instance, char* out, size_t outSize);
    static bool IsReplicableClass(const char* className);

    int replicatesignal(lua_State* luaState)
    {

        luaL_checktype(luaState, 1, LUA_TUSERDATA);

        if (strcmp(luaL_typename(luaState, 1), "RBXScriptSignal") != 0)
            luaL_typeerror(luaState, 1, "RBXScriptSignal");

        const uintptr_t userdata = reinterpret_cast<uintptr_t>(lua_touserdata(luaState, 1));
        uintptr_t eventInstance = 0;

        if (!TryReadPtr(userdata, &eventInstance) || !eventInstance || !IsPointerValid(eventInstance))
            luaL_error(luaState, "signal cannot be replicated");

        uintptr_t owningInstance = 0;
        char ownerClass[128] = {};
        if (!TryReadPtr(eventInstance + ClientOffsets::RemoteEvent::OwningInstance, &owningInstance) ||
            !owningInstance || !IsPointerValid(owningInstance))
            luaL_error(luaState, "signal cannot be replicated");

        if (read_instance_class_name(owningInstance, ownerClass, sizeof(ownerClass)) &&
            (strcmp(ownerClass, "Workspace") == 0 || strcmp(ownerClass, "DataModel") == 0))
            luaL_error(luaState, "signal cannot be replicated");

        const uintptr_t descriptor = *reinterpret_cast<uintptr_t*>(eventInstance);
        const uintptr_t signature = *reinterpret_cast<uintptr_t*>(descriptor + ClientOffsets::RemoteEvent::SignatureFromDescriptor);

        std::vector<Roadblocks::RobloxType*> parameterTypes;

        for (uintptr_t current = signature + ClientOffsets::RemoteEvent::SignatureTypesStart; current; current += ClientOffsets::RemoteEvent::SignatureTypeStride)
        {
            if (!IsPointerValid(reinterpret_cast<uintptr_t*>(current)))
                break;

            uintptr_t typePtr = *reinterpret_cast<uintptr_t*>(current);

            if (!typePtr || !IsPointerValid(reinterpret_cast<uintptr_t*>(typePtr)))
                break;

            parameterTypes.push_back(reinterpret_cast<Roadblocks::RobloxType*>(typePtr));
        }

        if (lua_gettop(luaState) > static_cast<int>(parameterTypes.size() + 1))
            lua_settop(luaState, static_cast<int>(parameterTypes.size() + 1));

        std::vector<Roadblocks::Variant> argumentValues;
        argumentValues.reserve(parameterTypes.size());

        int currentArg = 2;

        for (const auto* engineType : parameterTypes)
        {
            Roadblocks::Variant value{};
            Roblox::CastArgs(luaState, currentArg, &value, true, 0);

            if (!value.type || value.type->typeIdentifier != engineType->typeIdentifier)
            {
                switch (engineType->typeIdentifier)
                {
                case 2:
                    value.type = engineType;
                    *reinterpret_cast<int32_t*>(const_cast<char*>(value.value.data)) = static_cast<int32_t>(lua_tonumber(luaState, currentArg));
                    break;
                case 3:
                    value.type = engineType;
                    *reinterpret_cast<int64_t*>(const_cast<char*>(value.value.data)) = llround(lua_tonumber(luaState, currentArg));
                    break;
                case 4:
                    value.type = engineType;
                    *reinterpret_cast<float*>(const_cast<char*>(value.value.data)) = static_cast<float>(lua_tonumber(luaState, currentArg));
                    break;
                default:
                    break;
                }
            }

            argumentValues.push_back(value);
            ++currentArg;
        }

        Roadblocks::RemoteEventInvocationTargetOptions options{};
        options.target = nullptr;
        options.isExcludeTarget = Roadblocks::EventTargetInclusion::OnlyTarget;

        const uintptr_t owningVTable = *reinterpret_cast<uintptr_t*>(owningInstance);

        const auto raiseEventInvocation = *reinterpret_cast<void(**)(
            uintptr_t*,
            uintptr_t*,
            std::vector<Roadblocks::Variant>*,
            Roadblocks::RemoteEventInvocationTargetOptions*
            )>(owningVTable + ClientOffsets::RemoteEvent::RaiseEventVftSlot);

        raiseEventInvocation(
            reinterpret_cast<uintptr_t*>(owningInstance),
            reinterpret_cast<uintptr_t*>(descriptor),
            &argumentValues,
            &options
        );

        return 0;
    }

    static void dispatch_touch_signal(lua_State* L, int ownerIndex, int otherIndex, const char* signalName)
    {
        ownerIndex = lua_absindex(L, ownerIndex);
        otherIndex = lua_absindex(L, otherIndex);

        const int originalTop = lua_gettop(L);

        lua_getfield(L, ownerIndex, signalName);
        if (lua_isnil(L, -1))
        {
            lua_settop(L, originalTop);
            return;
        }

        lua_pushvalue(L, otherIndex);

        lua_State* co = lua_newthread(L);
        lua_pushvalue(L, originalTop + 1);
        lua_xmove(L, co, 1);
        lua_pushvalue(L, originalTop + 2);
        lua_xmove(L, co, 1);
        lua_settop(L, originalTop);

        firesignal(co);
    }

    int firetouchinterest(lua_State* LS) {

        luaL_checktype(LS, 1, LUA_TUSERDATA);
        luaL_checktype(LS, 2, LUA_TUSERDATA);

        uintptr_t BasePart = *reinterpret_cast<uintptr_t*>(lua_touserdata(LS, 1));
        uintptr_t BasePartTouch = *reinterpret_cast<uintptr_t*>(lua_touserdata(LS, 2));

        static std::mutex s_touchMutex;
        static std::unordered_set<uint64_t> s_activeTouches;
        const uint64_t pairKey = (BasePart < BasePartTouch)
            ? (static_cast<uint64_t>(BasePart) ^ (static_cast<uint64_t>(BasePartTouch) * 0x9e3779b97f4a7c15ULL))
            : (static_cast<uint64_t>(BasePartTouch) ^ (static_cast<uint64_t>(BasePart) * 0x9e3779b97f4a7c15ULL));

        int Toggle = 0;
        if (lua_isboolean(LS, 3)) {
            std::lock_guard<std::mutex> lock(s_touchMutex);
            if (s_activeTouches.contains(pairKey)) {
                Toggle = 1;
                s_activeTouches.erase(pairKey);
            }
            else {
                Toggle = 0;
                s_activeTouches.insert(pairKey);
            }
        }
        else if (lua_isnumber(LS, 3)) {
            Toggle = (int)lua_tonumber(LS, 3);
            std::lock_guard<std::mutex> lock(s_touchMutex);
            if (Toggle == 0)
                s_activeTouches.insert(pairKey);
            else
                s_activeTouches.erase(pairKey);
        }
        else if (lua_isnoneornil(LS, 3)) {
            Toggle = 0;
            std::lock_guard<std::mutex> lock(s_touchMutex);
            s_activeTouches.insert(pairKey);
        }

        if (BasePart && BasePartTouch) {
            uintptr_t Touch1 = 0;
            uintptr_t Touch2 = 0;
            signal_safe_read(reinterpret_cast<void*>(BasePart + ClientOffsets::BasePart::Primitive), &Touch1, sizeof(Touch1));
            signal_safe_read(reinterpret_cast<void*>(BasePartTouch + ClientOffsets::BasePart::Primitive), &Touch2, sizeof(Touch2));

            if (Touch1 && Touch2) {
                uintptr_t Overlap = 0;
                signal_safe_read(reinterpret_cast<void*>(Touch1 + ClientOffsets::BasePart::PrimitiveStructure::Overlap), &Overlap, sizeof(Overlap));
                if (Overlap) {
                    Roblox::FireTouchInterest(Overlap, Touch1, Touch2, Toggle != 0, true);
                }
            }
        }

        dispatch_touch_signal(LS, 1, 2, Toggle == 0 ? "Touched" : "TouchEnded");
        dispatch_touch_signal(LS, 2, 1, Toggle == 0 ? "Touched" : "TouchEnded");

        return 0;
    }

    int getsignalwhitelist(lua_State* L)
    {

        lua_newtable(L);
        int idx = 1;

        const char* signals[][2] = {
            { "Kill", ("Player") },
            { "Died", ("Humanoid") },
            { "Changed", ("BasePart") },
            { "Touched", ("BasePart") },
            { "TouchEnded", ("BasePart") },
            { "ChildAdded", ("Instance") },
            { "ChildRemoved", ("Instance") },
            { "DescendantAdded", ("Instance") },
            { "DescendantRemoving", ("Instance") },
            { "AncestryChanged", ("Instance") },
            { "PropertyChanged", ("Instance") },
            { "GetPropertyChangedSignal", ("Instance") },
            { "AttributeChanged", ("Instance") },
            { "AttributeChanged", ("Instance") },
            { "InputBegan", ("UserInputService") },
            { "InputEnded", ("UserInputService") },
            { "InputChanged", ("UserInputService") },
            { "RenderStepped", ("RunService") },
            { "Heartbeat", ("RunService") },
            { "Stepped", ("RunService") },
            { "Button1Down", ("Mouse") },
            { "Button1Up", ("Mouse") },
            { "Button2Down", ("Mouse") },
            { "Button2Up", ("Mouse") },
            { "Idle", ("Mouse") },
            { "Move", ("Mouse") },
            { "WheelForward", ("Mouse") },
            { "WheelBackward", ("Mouse") },
            { "CharacterAdded", ("Players") },
            { "CharacterRemoving", ("Players") },
            { "PlayerAdded", ("Players") },
            { "PlayerRemoving", ("Players") },
            { "Chatted", ("Players") },
            { "MembershipChanged", ("Players") },
            { "Activated", ("Tool") },
            { "Deactivated", ("Tool") },
            { "Equipped", ("Tool") },
            { "Unequipped", ("Tool") },
            { "OnServerEvent", ("RemoteEvent") },
            { "OnClientEvent", ("RemoteEvent") },
            { "Triggered", ("ProximityPrompt") },
            { "TriggerEnded", ("ProximityPrompt") },
            { "MouseClick", ("ClickDetector") },
            { "RightMouseClick", ("ClickDetector") },
        };

        for (auto& sig : signals) {
            lua_newtable(L);
            lua_pushstring(L, sig[0]);
            lua_setfield(L, -2, "Event");
            lua_pushstring(L, sig[1]);
            lua_setfield(L, -2, "Parent");
            lua_rawseti(L, -2, idx++);
        }

        return 1;
    }

    static const char* GetRobloxTypeName(int typeIdentifier)
    {
        switch (typeIdentifier)
        {
        case 1: return "string";
        case 2: return "bool";
        case 3: return "int";
        case 4: return "float";
        case 5: return "double";
        case 6: return "UDim";
        case 7: return "UDim2";
        case 8: return "BrickColor";
        case 9: return "Color3";
        case 10: return "Vector2";
        case 11: return "Vector3";
        case 12: return "CFrame";
        case 13: return "Ray";
        case 14: return "Enum";
        case 15: return "Axes";
        case 16: return "Faces";
        case 17: return "Instance";
        case 18: return "Dictionary";
        case 19: return "Array";
        case 20: return "NumberSequence";
        case 21: return "NumberSequenceKeypoint";
        case 22: return "ColorSequence";
        case 23: return "ColorSequenceKeypoint";
        case 24: return "NumberRange";
        case 25: return "Rect";
        case 26: return "Region3";
        case 27: return "Region3int16";
        case 28: return "Vector2int16";
        case 29: return "Vector3int16";
        case 30: return "PhysicalProperties";
        case 31: return "DockWidgetPluginGuiInfo";
        case 32: return "NumberSequenceKeypoint";
        case 33: return "rotation";
        case 34: return "PathWaypoint";
        case 35: return "TweenInfo";
        case 36: return "RaycastParams";
        case 37: return "Color3uint8";
        case 38: return "UniqueId";
        case 39: return "Font";
        default: return "Unknown";
        }
    }

    static bool read_engine_string(uintptr_t stringObject, char* out, size_t outSize)
    {
        if (!stringObject || !IsPointerValid(stringObject, 0x20))
            return false;

        size_t length = 0;
        size_t capacity = 0;
        if (!signal_safe_read(reinterpret_cast<void*>(stringObject + 0x10), &length, sizeof(length)) ||
            !signal_safe_read(reinterpret_cast<void*>(stringObject + 0x18), &capacity, sizeof(capacity)))
            return false;

        if (length == 0 || length >= outSize || capacity < length)
            return false;

        uintptr_t data = stringObject;
        if (capacity >= 16)
        {
            if (!signal_safe_read(reinterpret_cast<void*>(stringObject), &data, sizeof(data)) ||
                !data || !IsPointerValid(data, length))
                return false;
        }

        if (!signal_safe_read(reinterpret_cast<void*>(data), out, length))
            return false;
        out[length] = '\0';
        return out[0] != '\0';
    }

    static bool read_instance_class_name(uintptr_t instance, char* out, size_t outSize)
    {
        uintptr_t classDescriptor = 0;
        if (!signal_safe_read(reinterpret_cast<void*>(instance + Offsets::Instance::ClassDescriptor),
            &classDescriptor, sizeof(classDescriptor)) ||
            !classDescriptor || !IsPointerValid(classDescriptor))
            return false;

        uintptr_t nameString = 0;
        signal_safe_read(reinterpret_cast<void*>(classDescriptor + Offsets::Instance::ClassName),
            &nameString, sizeof(nameString));

        return read_engine_string(nameString, out, outSize) ||
            read_engine_string(classDescriptor + Offsets::Instance::ClassName, out, outSize);
    }

    static bool IsReplicableClass(const char* className)
    {
        if (!className)
            return false;

        static const char* kClasses[] = {
            "RemoteEvent", "UnreliableRemoteEvent", "RemoteFunction",
            "UnvalidatedRemoteEvent", "Tool", "ClickDetector", "ProximityPrompt",
            "Player", "Humanoid", "Players",

            "Frame", "TextButton", "ImageButton", "TextLabel", "ImageLabel",
            "GuiButton", "GuiObject", "ScreenGui", "SurfaceGui", "BillboardGui",
            nullptr
        };

        for (int i = 0; kClasses[i]; ++i)
        {
            if (strcmp(className, kClasses[i]) == 0)
                return true;
        }
        return false;
    }

    int cansignalreplicate(lua_State* L)
    {

        if (!lua_isuserdata(L, 1)) {
            lua_pushboolean(L, false);
            return 1;
        }

        if (strcmp(luaL_typename(L, 1), "RBXScriptSignal") != 0) {
            lua_pushboolean(L, false);
            return 1;
        }

        __try {
            uintptr_t userdata = reinterpret_cast<uintptr_t>(lua_touserdata(L, 1));
            uintptr_t eventInstance = 0;
            if (!signal_safe_read(reinterpret_cast<void*>(userdata), &eventInstance, sizeof(eventInstance)) || !eventInstance || !IsPointerValid(eventInstance)) {
                lua_pushboolean(L, false);
                return 1;
            }

            uintptr_t owningInstance = 0;
            if (!signal_safe_read(reinterpret_cast<void*>(eventInstance + ClientOffsets::RemoteEvent::OwningInstance), &owningInstance, sizeof(owningInstance)) || !owningInstance || !IsPointerValid(owningInstance)) {
                lua_pushboolean(L, false);
                return 1;
            }

            char className[128] = {};
            if (!read_instance_class_name(owningInstance, className, sizeof(className))) {
                lua_pushboolean(L, false);
                return 1;
            }

            lua_pushboolean(L, IsReplicableClass(className) ? 1 : 0);
            return 1;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            lua_pushboolean(L, false);
            return 1;
        }
    }

    static bool ReadSignalDescriptor(lua_State* L, int index, uintptr_t& outEventInstance, uintptr_t& outDescriptor, uintptr_t& outSignature, uintptr_t& outSignatureEnd)
    {
        if (!lua_isuserdata(L, index))
            return false;

        uintptr_t userdata = reinterpret_cast<uintptr_t>(lua_touserdata(L, index));

        uintptr_t eventInstance = 0;
        if (!signal_safe_read(reinterpret_cast<void*>(userdata), &eventInstance, sizeof(eventInstance)))
            return false;
        if (!eventInstance || !IsPointerValid(eventInstance))
            return false;

        uintptr_t descriptor = 0;
        if (!signal_safe_read(reinterpret_cast<void*>(eventInstance), &descriptor, sizeof(descriptor)))
            return false;
        if (!descriptor || !IsPointerValid(descriptor))
            return false;

        uintptr_t signature = 0, signatureEnd = 0;
        if (!signal_safe_read(reinterpret_cast<void*>(descriptor + ClientOffsets::RemoteEvent::SignatureFromDescriptor), &signature, sizeof(signature)))
            return false;
        if (!signal_safe_read(reinterpret_cast<void*>(descriptor + ClientOffsets::RemoteEvent::SignatureFromDescriptor + 0x8), &signatureEnd, sizeof(signatureEnd)))
            return false;
        if (!signature || !IsPointerValid(signature) || signatureEnd < signature)
            return false;

        outEventInstance = eventInstance;
        outDescriptor = descriptor;
        outSignature = signature;
        outSignatureEnd = signatureEnd;
        return true;
    }

    static bool read_msvc_string_at(uintptr_t stringObject, char* out, size_t cap)
    {
        if (!stringObject || !IsPointerValid(stringObject) || cap < 2)
            return false;

        uint64_t size = 0;
        if (!signal_safe_read(reinterpret_cast<void*>(stringObject + 0x10), &size, sizeof(size)))
            return false;
        if (size == 0 || size >= cap)
            size = cap - 1;

        uintptr_t data = stringObject;
        if (size > 15)
        {
            if (!signal_safe_read(reinterpret_cast<void*>(stringObject), &data, sizeof(data)))
                return false;
            if (!data || !IsPointerValid(data))
                return false;
        }

        if (!signal_safe_read(reinterpret_cast<void*>(data), out, static_cast<size_t>(size)))
            return false;
        out[size] = '\0';
        return out[0] != '\0';
    }

    static bool read_signal_argument(const uintptr_t typePtr, char* nameOut, size_t nameCap, char* classOut, size_t classCap)
    {
        bool gotName = read_msvc_string_at(typePtr + 0x08, nameOut, nameCap);
        if (!gotName && nameOut && nameCap) nameOut[0] = '\0';

        bool gotClass = false;
        uintptr_t classObject = 0;
        if (signal_safe_read(reinterpret_cast<void*>(typePtr + 0x30), &classObject, sizeof(classObject)) &&
            classObject && IsPointerValid(classObject))
        {
            gotClass = read_msvc_string_at(classObject + 0x08, classOut, classCap);
        }
        if (!gotClass)
        {
            int typeIdentifier = 0;
            if (typePtr && signal_safe_read(reinterpret_cast<void*>(typePtr + 0x30), &typeIdentifier, sizeof(typeIdentifier)))
            {
                const char* fallback = GetRobloxTypeName(typeIdentifier);
                if (fallback && classOut && classCap)
                {
                    strncpy(classOut, fallback, classCap - 1);
                    classOut[classCap - 1] = '\0';
                    gotClass = classOut[0] != '\0';
                }
            }
        }
        return gotName && gotClass;
    }

    static bool IsIdentifierText(const char* s)
    {
        if (!s || !s[0]) return false;
        if (!std::isalpha(static_cast<unsigned char>(s[0])) && s[0] != '_') return false;
        for (size_t i = 1; s[i]; ++i)
        {
            if (!std::isalnum(static_cast<unsigned char>(s[i])) && s[i] != '_') return false;
        }
        return true;
    }

    static int WalkSignalArguments(lua_State* L, uintptr_t eventInstance, uintptr_t signature, uintptr_t signatureEnd, bool wantInfo)
    {
        lua_newtable(L);
        int idx = 1;

        auto emit = [&](uintptr_t slot) -> bool
            {
                if (!slot || !IsPointerValid(slot))
                    return false;

                uintptr_t node = 0;
                if (!signal_safe_read(reinterpret_cast<void*>(slot), &node, sizeof(node)) ||
                    !node || !IsPointerValid(node))
                    return false;

                char typeBuf[128] = { 0 };
                read_msvc_string_at(node + 0x08, typeBuf, sizeof(typeBuf));
                if (!typeBuf[0] || !IsIdentifierText(typeBuf))
                    return false;

                char nameBuf[128] = { 0 };
                uintptr_t namePtr = 0;
                if (signal_safe_read(reinterpret_cast<void*>(slot + 0x68), &namePtr, sizeof(namePtr)) &&
                    namePtr && IsPointerValid(namePtr))
                    read_msvc_string_at(namePtr, nameBuf, sizeof(nameBuf));

                struct NameFix { const char* from; const char* to; };
                static const NameFix kNameFixes[] = {
                    { "position", "otherPart" },
                    { "input",    "gameProcessedEvent" },
                };
                for (const NameFix& Fix : kNameFixes)
                    if (std::strcmp(nameBuf, Fix.from) == 0)
                    {
                        std::strcpy(nameBuf, Fix.to);
                        break;
                    }

                if (wantInfo)
                {
                    lua_newtable(L);
                    lua_pushstring(L, IsIdentifierText(nameBuf) ? nameBuf : "Unknown");
                    lua_setfield(L, -2, "Name");
                    lua_pushstring(L, typeBuf);
                    lua_setfield(L, -2, "Type");
                    lua_rawseti(L, -2, idx++);
                }
                else
                {
                    lua_pushstring(L, typeBuf);
                    lua_rawseti(L, -2, idx++);
                }
                return true;
            };

        if (signature && signatureEnd > signature)
        {
            const uintptr_t stride = ClientOffsets::RemoteEvent::SignatureTypeStride;
            const uintptr_t start = ClientOffsets::RemoteEvent::SignatureTypesStart;
            if (stride && stride < 0x1000)
            {
                for (uintptr_t cur = signature + start;
                    cur < signatureEnd && idx < 64;
                    cur += stride)
                    emit(cur);
            }
        }

        if (idx == 1 && eventInstance && IsPointerValid(eventInstance))
        {
            uintptr_t listRoot = 0;
            if (signal_safe_read(reinterpret_cast<void*>(eventInstance + 0x08), &listRoot, sizeof(listRoot)) &&
                listRoot && IsPointerValid(listRoot))
            {
                uintptr_t node = 0;
                if (signal_safe_read(reinterpret_cast<void*>(listRoot), &node, sizeof(node)))
                {
                    int guard = 0;
                    while (node && node != listRoot && guard++ < 256)
                    {
                        emit(node);
                        uintptr_t next = 0;
                        if (!signal_safe_read(reinterpret_cast<void*>(node), &next, sizeof(next)))
                            break;
                        node = next;
                    }
                }
            }
        }

        return 1;
    }

    int getsignalargumentsinfo(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TUSERDATA);

        if (strcmp(luaL_typename(L, 1), "RBXScriptSignal") != 0)
            luaL_typeerror(L, 1, "RBXScriptSignal");

        uintptr_t eventInstance, descriptor, signature, signatureEnd;
        if (!ReadSignalDescriptor(L, 1, eventInstance, descriptor, signature, signatureEnd))
        {
            lua_newtable(L);
            return 1;
        }

        return WalkSignalArguments(L, eventInstance, signature, signatureEnd, true);
    }

    int getsignalarguments(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TUSERDATA);

        if (strcmp(luaL_typename(L, 1), "RBXScriptSignal") != 0)
            luaL_typeerror(L, 1, "RBXScriptSignal");

        uintptr_t eventInstance, descriptor, signature, signatureEnd;
        if (!ReadSignalDescriptor(L, 1, eventInstance, descriptor, signature, signatureEnd))
        {
            lua_newtable(L);
            return 1;
        }

        return WalkSignalArguments(L, eventInstance, signature, signatureEnd, false);
    }

    void ForgetRenderStepBinding(lua_State* L, const std::string& name)
    {
        for (auto it = RenderStepBindings.begin(); it != RenderStepBindings.end(); ++it)
        {
            if (it->Name == name)
            {
                lua_unref(L, it->FunctionRef);
                lua_unref(L, it->ThreadRef);
                RenderStepBindings.erase(it);
                return;
            }
        }
    }

    void RecordRenderStepBinding(lua_State* L)
    {
        int nameIdx = 2;
        int prioIdx = 3;
        int funcIdx = 4;

        if (lua_isstring(L, 1) && (lua_isfunction(L, 3) || lua_isfunction(L, 4)))
        {
            nameIdx = 1;
            prioIdx = 2;
            funcIdx = 3;
        }

        if (!lua_isstring(L, nameIdx) || !lua_isfunction(L, funcIdx))
            return;

        RenderStepBinding binding;
        binding.Name = lua_tostring(L, nameIdx);

        double priority = 0.0;
        if (lua_isnumber(L, prioIdx))
        {
            priority = lua_tonumber(L, prioIdx);
        }
        else if (lua_isuserdata(L, prioIdx))
        {
            lua_getfield(L, prioIdx, "Value");
            if (lua_isnumber(L, -1))
                priority = lua_tonumber(L, -1);
            lua_pop(L, 1);
        }
        binding.Priority = priority;

        ForgetRenderStepBinding(L, binding.Name);

        lua_pushvalue(L, funcIdx);
        binding.FunctionRef = lua_ref(L, -1);
        lua_pop(L, 1);

        lua_pushthread(L);
        binding.ThreadRef = lua_ref(L, -1);
        lua_pop(L, 1);

        binding.OwnerState = L;

        RenderStepBindings.push_back(std::move(binding));
    }

    void ForgetRenderStepBindingByArg(lua_State* L)
    {
        if (lua_isstring(L, 2))
            ForgetRenderStepBinding(L, lua_tostring(L, 2));
        else if (lua_isstring(L, 1))
            ForgetRenderStepBinding(L, lua_tostring(L, 1));
    }

    int record_renderstep_lua(lua_State* L)
    {
        RecordRenderStepBinding(L);
        return 0;
    }

    int forget_renderstep_lua(lua_State* L)
    {
        ForgetRenderStepBindingByArg(L);
        return 0;
    }

    int getrendersteppedlist(lua_State* L)
    {

        lua_newtable(L);
        const int resultIndex = lua_gettop(L);
        int counter = 1;

        for (const auto& binding : RenderStepBindings)
        {

            lua_State* owner = binding.OwnerState ? binding.OwnerState : L;
            const bool sameVM = (owner == L) ||
                (owner && L && lua_tothread(owner, lua_absindex(owner, 0)) == nullptr );

            lua_newtable(L);

            lua_pushlstring(L, binding.Name.data(), binding.Name.size());
            lua_setfield(L, -2, "Name");

            lua_pushnumber(L, binding.Priority);
            lua_setfield(L, -2, "Priority");

            if (owner == L)
            {
                lua_getref(L, binding.FunctionRef);
                if (lua_isfunction(L, -1))
                {
                    lua_pushvalue(L, -1);
                    lua_setfield(L, -2, "Function");
                }
                lua_pop(L, 1);

                lua_getref(L, binding.ThreadRef);
                if (lua_isthread(L, -1))
                    lua_setfield(L, -2, "Thread");
                else
                    lua_pop(L, 1);
            }

            lua_rawseti(L, resultIndex, counter++);
        }

        lua_settop(L, resultIndex);
        return 1;
    }

    uintptr_t get_weak_object_ptr_signal(uintptr_t signalPtr) {
        const auto slot_wrapper = *reinterpret_cast<std::uintptr_t*>(signalPtr + Offsets::connection::slot_wrapper);
        if (!slot_wrapper)
            return NULL;

        std::uintptr_t weak_object_ptr = NULL;
        if (slot_wrapper == (*reinterpret_cast<std::uintptr_t*>(signalPtr + Offsets::connection::slot_wrapper_self) + 0x18)) {
            weak_object_ptr = *reinterpret_cast<std::uintptr_t*>(slot_wrapper + Offsets::slot_wrapper::weak_object_ref);
        }

        return weak_object_ptr;
    }

    lua_State* get_connection_thread_signal(std::uintptr_t weak_obj) {
        const auto thread = *reinterpret_cast<lua_State**>(weak_obj + Offsets::slot_wrapper::thread);

        if (!thread)
            return NULL;

        if (thread->tt != LUA_TTHREAD)
            return NULL;

        return thread;
    };

    Closure* get_connection_function_signal(std::uintptr_t weak_obj) {
        const auto function_id = *reinterpret_cast<std::int32_t*>(weak_obj + Offsets::slot_wrapper::function_id);
        if (!function_id) return 0;

        lua_State* thread = get_connection_thread_signal(weak_obj);
        if (!thread) return 0;

        lua_getref(thread, function_id);
        if (lua_isfunction(thread, -1)) {
            auto cl = clvalue(luaA_toobject(thread, -1));
            lua_pop(thread, 1);
            return cl;
        }

        lua_pop(thread, 1);

        return 0;
    };

    int Defersignal(lua_State* L) {

        luaL_checktype(L, 1, LUA_TUSERDATA);

        std::string Check = luaL_typename(L, 1);
        if (Check != "RBXScriptSignal")
            luaL_argerror(L, 1, ("Expected RBXScriptSignal got " + Check).c_str());

        lua_getfield(L, 1, "Connect");
        lua_pushvalue(L, 1);
        lua_pushcclosure(L, [](lua_State*) -> int { return 0; }, 0, 0);
        lua_pcall(L, 2, 1, 0);

        const auto UserData = *reinterpret_cast<std::uintptr_t*>(lua_touserdata(L, -1));
        auto signal = *reinterpret_cast<std::uintptr_t*>(UserData + Offsets::connection::next);

        lua_getfield(L, -1, "Disconnect");
        lua_insert(L, -2);
        lua_pcall(L, 1, 0, 0);
        lua_remove(L, 1);

        if (!signal)
            return 0;

        int ArgumentCount = lua_gettop(L);

        auto count = 1;

        do {
            const auto weak_ref = get_weak_object_ptr_signal(signal);
            if (weak_ref) {
                const auto function = get_connection_function_signal(weak_ref);
                if (function) {
                    setclvalue(L, L->top, function);
                    L->top++;

                    for (int i = 1; i <= ArgumentCount; i++)
                        lua_pushvalue(L, i);

                    Roblox::TaskDeferT(L);
                }
            }

            signal = *reinterpret_cast<std::uintptr_t*>(signal + Offsets::connection::next);
        } while (signal != 0);

        return 0;
    };

    void register_lib(lua_State* L)
    {
        if (!L) return;

        luaL_newmetatable(L, "connection_signal_object");
        lua_pushcfunction(L, connection_index, "connection_index");
        lua_setfield(L, -2, "__index");
        lua_pushcfunction(L, connection_newindex, "connection_newindex");
        lua_setfield(L, -2, "__newindex");
        lua_pushstring(L, "Connection");
        lua_setfield(L, -2, "__type");
        lua_pop(L, 1);

        Runtime->make_global(L, "fireproximityprompt", fireproximityprompt, Signals::funcnameinc++);
        Runtime->make_global(L, "fireclickdetector", fireclickdetector, Signals::funcnameinc++);
        Runtime->make_global(L, "firetouchinterest", firetouchinterest, Signals::funcnameinc++);
        Runtime->make_global(L, "getconnections", getconnectionsV2, Signals::funcnameinc++);
        Runtime->make_global(L, "getfriends", getconnectionsV2, Signals::funcnameinc++);
        Runtime->make_global(L, "get_signal_cons", getconnections, Signals::funcnameinc++);
        Runtime->make_global(L, "getconnection", getconnection, Signals::funcnameinc++);
        Runtime->make_global(L, "firesignal", firesignal, Signals::funcnameinc++);
        Runtime->make_global(L, "replicatesignal", replicatesignal, Signals::funcnameinc++);
        Runtime->make_global(L, "setproximitypromptduration", setproximitypromptduration, Signals::funcnameinc++);
        Runtime->make_global(L, "getproximitypromptduration", getproximitypromptduration, Signals::funcnameinc++);
        Runtime->make_global(L, "getsignalwhitelist", getsignalwhitelist, Signals::funcnameinc++);
        Runtime->make_global(L, "cansignalreplicate", cansignalreplicate, Signals::funcnameinc++);
        Runtime->make_global(L, "getsignalargumentsinfo", getsignalargumentsinfo, Signals::funcnameinc++);
        Runtime->make_global(L, "getsignalarguments", getsignalarguments, Signals::funcnameinc++);

        Runtime->make_global(L, "getrendersteppedlist", getrendersteppedlist, Signals::funcnameinc++);
        Runtime->make_global(L, "defersignal", Defersignal, Signals::funcnameinc++);

        const std::string bytecode = Execution::CompileScript(CustomSignalFactory);
        if (luau_load(L, "=SkidBaseV2.Signal", bytecode.data(), bytecode.size(), 0) != LUA_OK) lua_error(L);
        task_scheduler::SetProtoCapabilities(clvalue(luaA_toobject(L, -1))->l.p, &MaxCapabilities);
        lua_getglobal(L, "task");
        lua_getfield(L, -1, "spawn");
        lua_remove(L, -2);
        if (lua_pcall(L, 1, 1, 0) != LUA_OK) lua_error(L);
        lua_pushvalue(L, -1); lua_setglobal(L, "VoltSignal");
        lua_setglobal(L, "Signal");
    }

    void ResetLibraryState()
    {
        TrackedConnectionsBySignal.clear();
        TrackedConnectionsByConn.clear();
        g_connection_cache.clear();
        g_fired_connections.clear();
        g_slot_function_ref_cache.clear();
        g_slot_sweep_failed.clear();
        RenderStepBindings.clear();
    }
}
