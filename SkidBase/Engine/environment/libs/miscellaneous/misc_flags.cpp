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

    int setfpscap(lua_State* L) {

        luaL_checktype(L, 1, LUA_TNUMBER);
        double fps = lua_tonumber(L, 1);

        luaL_argcheck(L, std::isfinite(fps) && fps >= 0 && fps <= INT32_MAX, 1, "FPS cap is outside the supported range");

        __try {
            *reinterpret_cast<int32_t*>(Offsets::Flags::TaskSchedulerTargetFps) = static_cast<int32_t>(fps);
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            luaL_error(L, "FPS cap storage is unavailable");
        }
        return 0;
    }

    int getfpscap(lua_State* L)
    {

        __try {
            const int32_t cap = *reinterpret_cast<int32_t*>(Offsets::Flags::TaskSchedulerTargetFps);
            lua_pushinteger(L, cap > 0 ? cap : 60);
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            lua_pushnumber(L, 60);
        }
        return 1;
    }

    namespace FFlagAccess
    {
        inline bool SafeRead(uintptr_t addr, void* out, size_t size)
        {
            if (!addr || !out || !size)
                return false;

            MEMORY_BASIC_INFORMATION mbi{};
            if (VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi)) == 0)
                return false;
            if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
                return false;

            __try
            {
                memcpy(out, reinterpret_cast<void*>(addr), size);
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        inline bool SafeWrite(uintptr_t addr, const void* in, size_t size)
        {
            if (!addr || !in || !size)
                return false;

            MEMORY_BASIC_INFORMATION mbi{};
            if (VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi)) == 0)
                return false;
            if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
                return false;
            if (!(mbi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
                return false;

            __try
            {
                memcpy(reinterpret_cast<void*>(addr), in, size);
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        inline bool ReadStdString(uintptr_t addr, std::string& out)
        {
            size_t size = 0, capacity = 0;
            if (!SafeRead(addr + 16, &size, sizeof(size)))
                return false;
            if (!SafeRead(addr + 24, &capacity, sizeof(capacity)))
                return false;
            if (size > 0x10000 || capacity > 0x10000 || size > capacity)
                return false;

            if (capacity < 16)
            {
                char buffer[17] = {};
                if (!SafeRead(addr, buffer, size ? size : 1))
                    return false;
                buffer[size] = '\0';
                out.assign(buffer, size);
                return true;
            }

            uintptr_t ptr = 0;
            if (!SafeRead(addr, &ptr, sizeof(ptr)) || !ptr)
                return false;
            out.resize(size);
            if (size && !SafeRead(ptr, out.data(), size))
                return false;
            return true;
        }

        inline bool WriteStdString(uintptr_t addr, const std::string& value)
        {
            size_t size = 0, capacity = 0;
            if (!SafeRead(addr + 16, &size, sizeof(size)))
                return false;
            if (!SafeRead(addr + 24, &capacity, sizeof(capacity)))
                return false;
            if (value.size() > capacity || capacity > 0x10000)
                return false;

            if (capacity < 16)
            {
                char buffer[16] = {};
                memcpy(buffer, value.data(), value.size());
                if (!SafeWrite(addr, buffer, 16))
                    return false;
                size_t newSize = value.size();
                return SafeWrite(addr + 16, &newSize, sizeof(newSize));
            }

            uintptr_t ptr = 0;
            if (!SafeRead(addr, &ptr, sizeof(ptr)) || !ptr)
                return false;
            if (value.size() && !SafeWrite(ptr, value.data(), value.size()))
                return false;
            char term = '\0';
            SafeWrite(ptr + value.size(), &term, 1);
            const size_t newSize = value.size();
            return SafeWrite(addr + 16, &newSize, sizeof(size_t));
        }

        inline bool LooksLikeFlagName(const std::string& s)
        {
            if (s.size() < 4 || s.size() > 128)
                return false;
            for (char c : s)
            {
                if (!isalnum(static_cast<unsigned char>(c)) && c != '_')
                    return false;
            }
            return s[0] != '_' && isalpha(static_cast<unsigned char>(s[0]));
        }

        inline bool ReadNodeName(uintptr_t node, std::string& out)
        {
            for (const uintptr_t offset : { ClientOffsets::Flags::Reg::NodeKey, FFlagOffsets::FFlagList::ToFlag })
            {
                const uintptr_t nameAddr = node + offset;
                if (ReadStdString(nameAddr, out) && LooksLikeFlagName(out))
                    return true;

                uintptr_t asCString = 0;
                if (SafeRead(nameAddr, &asCString, sizeof(asCString)) && asCString)
                {
                    char buffer[129] = {};
                    if (SafeRead(asCString, buffer, 128))
                    {
                        buffer[128] = '\0';
                        out.assign(buffer);
                        if (LooksLikeFlagName(out))
                            return true;
                    }
                }
            }
            return false;
        }

        inline uintptr_t FindFlagNodeExact(const std::string& name)
        {
            uintptr_t head = 0;
            uintptr_t headAddr = 0;
            uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
            if (!base)
                return 0;
            headAddr = ClientOffsets::Flags::Registry;
            uintptr_t indirectRegistry = 0;
            SafeRead(headAddr, &indirectRegistry, sizeof(indirectRegistry));
            for (uintptr_t registry : {headAddr, indirectRegistry})
            {
                if (!registry ||
                    !SafeRead(registry + ClientOffsets::Flags::Reg::ListHead, &head, sizeof(head)) || !head)
                    continue;
                uintptr_t node = 0;
                if (!SafeRead(head + ClientOffsets::Flags::Reg::NodeNext, &node, sizeof(node)))
                    continue;
                std::string nodeName;
                for (size_t steps = 0; node && node != head && steps < ClientOffsets::Flags::Reg::MaxFlags; ++steps)
                {
                    if (ReadNodeName(node, nodeName) && nodeName == name)
                        return node;
                    uintptr_t next = 0;
                    if (!SafeRead(node + ClientOffsets::Flags::Reg::NodeNext, &next, sizeof(next)))
                        break;
                    if (next == node)
                        break;
                    node = next;
                }
            }
            return 0;
        }

        inline uintptr_t FindFlagNode(const std::string& name)
        {
            if (uintptr_t exact = FindFlagNodeExact(name))
                return exact;

            static constexpr const char* kPrefixes[] = {
                "DFFlag", "FFlag", "DFInt", "FInt", "DFString", "FString", "SFFlag", "SFInt", "SFString"
            };
            for (const char* prefix : kPrefixes)
            {
                const size_t len = strlen(prefix);
                if (name.size() > len && name.compare(0, len, prefix) == 0)
                {
                    if (uintptr_t stripped = FindFlagNodeExact(name.substr(len)))
                        return stripped;
                }
            }
            return 0;
        }

        inline uintptr_t ValueAddr(uintptr_t node)
        {
            uintptr_t entry = 0;
            uintptr_t storage = 0;
            if (!node || !SafeRead(node + ClientOffsets::Flags::Reg::NodeEntry, &entry, sizeof(entry)) || !entry ||
                !SafeRead(entry + ClientOffsets::Flags::Reg::EntryStorage, &storage, sizeof(storage)))
                return 0;
            return storage;
        }

        enum class FlagKind { Unknown, Boolean, Integer, String };

        inline FlagKind GetFlagKind(uintptr_t node)
        {
            uintptr_t entry = 0;
            uintptr_t vtable = 0;
            if (!SafeRead(node + ClientOffsets::Flags::Reg::NodeEntry, &entry, sizeof(entry)) || !entry ||
                !SafeRead(entry, &vtable, sizeof(vtable)))
                return FlagKind::Unknown;
            if (vtable == ClientOffsets::Flags::ValueGetSetBoolVftable ||
                vtable == ClientOffsets::Flags::ValueGetSetDynamicBoolVftable ||
                vtable == REBASE(0x7298380))
                return FlagKind::Boolean;
            if (vtable == ClientOffsets::Flags::ValueGetSetIntVftable ||
                vtable == ClientOffsets::Flags::ValueGetSetDynamicIntVftable)
                return FlagKind::Integer;
            if (vtable == ClientOffsets::Flags::ValueGetSetStringVftable)
                return FlagKind::String;
            return FlagKind::Unknown;
        }

        inline bool ReadValueAsString(uintptr_t node, const std::string& name, std::string& out)
        {
            const uintptr_t valueAddr = ValueAddr(node);
            if (!valueAddr) return false;

            const FlagKind kind = GetFlagKind(node);
            const bool boolFlag = kind == FlagKind::Boolean;
            const bool intFlag = kind == FlagKind::Integer;

            if (boolFlag)
            {
                unsigned char b = 0;
                if (SafeRead(valueAddr, &b, sizeof(b)))
                {
                    out = b ? "true" : "false";
                    return true;
                }
                return false;
            }

            if (intFlag)
            {
                int32_t v = 0;
                if (SafeRead(valueAddr, &v, sizeof(v)))
                {
                    out = std::to_string(v);
                    return true;
                }
                return false;
            }

            if (kind == FlagKind::String && ReadStdString(valueAddr, out))
                return true;
            return false;
        }

        inline bool WriteValueFromString(uintptr_t node, const std::string& name, const std::string& value)
        {
            const uintptr_t valueAddr = ValueAddr(node);
            if (!valueAddr) return false;

            const FlagKind kind = GetFlagKind(node);
            const bool boolFlag = kind == FlagKind::Boolean;
            const bool intFlag = kind == FlagKind::Integer;

            if (boolFlag)
            {
                if (_stricmp(value.c_str(), "true") != 0 && _stricmp(value.c_str(), "false") != 0 &&
                    value != "0" && value != "1")
                    return false;
                unsigned char b = (_stricmp(value.c_str(), "true") == 0 || value == "1") ? 1 : 0;
                return SafeWrite(valueAddr, &b, sizeof(b));
            }

            if (intFlag)
            {
                char* end = nullptr;
                errno = 0;
                long long parsed = _strtoi64(value.c_str(), &end, 10);
                if (errno == ERANGE || end == value.c_str() || end != value.c_str() + value.size() ||
                    parsed < INT32_MIN || parsed > INT32_MAX)
                    return false;
                int32_t v32 = static_cast<int32_t>(parsed);
                return SafeWrite(valueAddr, &v32, sizeof(v32));
            }

            return kind == FlagKind::String && WriteStdString(valueAddr, value);
        }
    }

    namespace FFlagAccess
    {
        struct DirectFFlag
        {
            const char* name;
            bool isBool;
            uintptr_t addr;
        };

        inline const DirectFFlag* FindDirectFFlag(const std::string& rawName)
        {
            std::string stripped = rawName;
            static constexpr const char* kPrefixes[] = {
                "DFFlag", "FFlag", "DFInt", "FInt", "DFString", "FString", "SFFlag", "SFInt", "SFString"
            };
            for (const char* prefix : kPrefixes)
            {
                const size_t len = strlen(prefix);
                if (stripped.size() > len && stripped.compare(0, len, prefix) == 0)
                {
                    stripped = stripped.substr(len);
                    break;
                }
            }

            static const DirectFFlag kDirectFlags[] = {
                { "S2PhysicsSenderRate",    false, FFlagOffsets::FFlags::S2PhysicsSenderRate },
                { "FallHeightToggle",       true,  FFlagOffsets::FFlags::FallHeightToggle },
                { "TaskSchedulerTargetFps", false, FFlagOffsets::FFlags::TaskSchedulerTargetFps },
            };
            for (const auto& entry : kDirectFlags)
            {
                if (stripped == entry.name)
                    return &entry;
            }
            return nullptr;
        }
    }

    int setfflag(lua_State* L)
    {
        const char* name = luaL_checkstring(L, 1);
        const char* value = lua_isboolean(L, 2)
            ? (lua_toboolean(L, 2) ? "true" : "false")
            : luaL_checkstring(L, 2);

        const uintptr_t node = FFlagAccess::FindFlagNode(name);
        if (!node || FFlagAccess::GetFlagKind(node) == FFlagAccess::FlagKind::Unknown)
        {
            if (const auto* direct = FFlagAccess::FindDirectFFlag(name))
            {
                if (direct->isBool)
                {
                    if (_stricmp(value, "true") != 0 && _stricmp(value, "false") != 0 &&
                        strcmp(value, "0") != 0 && strcmp(value, "1") != 0)
                    {
                        lua_pushboolean(L, 0);
                        return 1;
                    }
                    const unsigned char b = (_stricmp(value, "true") == 0 || strcmp(value, "1") == 0) ? 1 : 0;
                    lua_pushboolean(L, FFlagAccess::SafeWrite(direct->addr, &b, sizeof(b)) ? 1 : 0);
                    return 1;
                }
                char* end = nullptr;
                errno = 0;
                const long long parsed = _strtoi64(value, &end, 10);
                if (errno == ERANGE || end == value || *end != '\0' || parsed < INT32_MIN || parsed > INT32_MAX)
                {
                    lua_pushboolean(L, 0);
                    return 1;
                }
                const int32_t v32 = static_cast<int32_t>(parsed);
                lua_pushboolean(L, FFlagAccess::SafeWrite(direct->addr, &v32, sizeof(v32)) ? 1 : 0);
                return 1;
            }
            if (!node)
            {
                lua_pushboolean(L, 0);
                return 1;
            }
        }

        lua_pushboolean(L, FFlagAccess::WriteValueFromString(node, name, value) ? 1 : 0);
        return 1;
    }

    int getfflag(lua_State* L)
    {
        const char* name = luaL_checkstring(L, 1);

        const uintptr_t node = FFlagAccess::FindFlagNode(name);
        if (!node || FFlagAccess::GetFlagKind(node) == FFlagAccess::FlagKind::Unknown)
        {
            if (const auto* direct = FFlagAccess::FindDirectFFlag(name))
            {
                if (direct->isBool)
                {
                    unsigned char b = 0;
                    if (!FFlagAccess::SafeRead(direct->addr, &b, sizeof(b)))
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                    lua_pushstring(L, b ? "true" : "false");
                    return 1;
                }
                int32_t v32 = 0;
                if (!FFlagAccess::SafeRead(direct->addr, &v32, sizeof(v32)))
                {
                    lua_pushnil(L);
                    return 1;
                }
                const std::string out = std::to_string(v32);
                lua_pushlstring(L, out.data(), out.size());
                return 1;
            }
            if (!node)
            {
                lua_pushnil(L);
                return 1;
            }
        }

        std::string value;
        if (!FFlagAccess::ReadValueAsString(node, name, value))
        {
            lua_pushnil(L);
            return 1;
        }

        lua_pushlstring(L, value.data(), value.size());
        return 1;
    }

    int getfflagtype(lua_State* L)
    {
        const char* name = luaL_checkstring(L, 1);
        const uintptr_t node = FFlagAccess::FindFlagNode(name);
        if (!node || FFlagAccess::GetFlagKind(node) == FFlagAccess::FlagKind::Unknown)
        {
            if (const auto* direct = FFlagAccess::FindDirectFFlag(name))
            {
                lua_pushstring(L, direct->isBool ? "bool" : "int");
                return 1;
            }
            lua_pushstring(L, "unknown");
            return 1;
        }

        switch (FFlagAccess::GetFlagKind(node))
        {
        case FFlagAccess::FlagKind::Boolean: lua_pushstring(L, "bool"); return 1;
        case FFlagAccess::FlagKind::Integer: lua_pushstring(L, "int"); return 1;
        case FFlagAccess::FlagKind::String:  lua_pushstring(L, "string"); return 1;
        default:                             lua_pushstring(L, "unknown"); return 1;
        }
    }
}
