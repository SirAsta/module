#include "reflection_detail.hpp"

namespace Reflection
{

    bool can_read(uintptr_t address, size_t size) noexcept
    {
        if (address < 0x10000)
            return false;

        MEMORY_BASIC_INFORMATION mbi = {};
        if (VirtualQuery(reinterpret_cast<void*>(address), &mbi, sizeof(mbi)) == 0)
            return false;

        if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
            return false;

        uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        return address + size >= address && address + size <= regionEnd;
    }

    uintptr_t seh_read_ptr(uintptr_t addr) noexcept {
        __try { return *reinterpret_cast<uintptr_t*>(addr); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    }

    bool seh_write_u32(uintptr_t addr, uint32_t val) noexcept {
        __try { *reinterpret_cast<uint32_t*>(addr) = val; return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    uint32_t seh_read_u32(uintptr_t addr) noexcept {
        __try { return *reinterpret_cast<uint32_t*>(addr); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    }

    int protected_getfield(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TUSERDATA);
        const char* property = luaL_checkstring(L, 2);
        lua_getfield(L, 1, property);
        return 1;
    }

    int protected_setfield(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TUSERDATA);
        const char* property = luaL_checkstring(L, 2);
        lua_pushvalue(L, 3);
        lua_setfield(L, 1, property);
        return 0;
    }

    bool set_property_value(lua_State* L, int instanceIndex, int propertyIndex, int valueIndex)
    {
        instanceIndex = lua_absindex(L, instanceIndex);
        propertyIndex = lua_absindex(L, propertyIndex);
        valueIndex = lua_absindex(L, valueIndex);
        const int top = lua_gettop(L);

        lua_pushcfunction(L, protected_setfield, "sethiddenproperty_set");
        lua_pushvalue(L, instanceIndex);
        lua_pushvalue(L, propertyIndex);
        lua_pushvalue(L, valueIndex);

        if (lua_pcall(L, 3, 0, 0) != LUA_OK)
        {
            lua_settop(L, top);
            return false;
        }

        lua_settop(L, top);
        return true;
    }
}
