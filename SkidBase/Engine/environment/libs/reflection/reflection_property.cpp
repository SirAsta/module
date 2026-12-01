#include "reflection_detail.hpp"

namespace Reflection
{

    const char* get_property_name(uintptr_t prop)
    {
        static thread_local std::array<char, 257> name{};
        uintptr_t pointer = 0;
        if (!prop || !read_value(prop + ClientOffsets::Property::Name, pointer) || !pointer) return nullptr;
        for (size_t i = 0; i < name.size(); ++i)
        {
            char c = 0;
            if (!read_value(pointer + i, c)) return nullptr;
            name[i] = c;
            if (c == '\0') return i ? name.data() : nullptr;
            if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7e) return nullptr;
        }
        return nullptr;
    }

    std::vector<uintptr_t> get_all_properties_for_instance(uintptr_t instance)
    {
        std::vector<uintptr_t> props;

        if (!instance || !can_read(instance + Offsets::Instance::ClassDescriptor, sizeof(uintptr_t)))
            return props;

        uintptr_t classDescriptor = seh_read_ptr(instance + Offsets::Instance::ClassDescriptor);
        if (!classDescriptor)
            return props;

        collect_class_properties(classDescriptor, props);
        return props;
    }

    uintptr_t get_instance_prop_by_name(lua_State* L, uintptr_t instance, const char* propName)
    {
        if (!propName || !*propName) return 0;
        if (const uintptr_t found = lookup_property_exact(L, instance, propName))
            return found;

        uintptr_t alias = 0;
        for (uintptr_t descriptor : get_all_properties_for_instance(instance))
        {
            const char* name = get_property_name(descriptor);
            if (!name) continue;
            if (strcmp(name, propName) == 0) return descriptor;
            if (!alias && _stricmp(name, propName) == 0) alias = descriptor;
        }
        return alias;
    }

    bool resolve_property(lua_State* L, std::uintptr_t& out_instance, std::uintptr_t& out_prop)
    {
        out_instance = 0;
        out_prop = 0;
        if (!lua_isuserdata(L, 1) || strcmp(luaL_typename(L, 1), "Instance") != 0 || lua_type(L, 2) != LUA_TSTRING)
            return false;
        void* userdata = lua_touserdata(L, 1);
        uintptr_t instance = 0;
        if (!userdata || !read_value(reinterpret_cast<uintptr_t>(userdata), instance) || !instance)
            return false;
        size_t length = 0;
        const char* propertyName = lua_tolstring(L, 2, &length);
        if (!propertyName || length == 0 || length > 256 || memchr(propertyName, '\0', length))
            return false;
        const uintptr_t descriptor = get_instance_prop_by_name(L, instance, propertyName);
        if (!descriptor) return false;
        out_instance = instance;
        out_prop = descriptor;
        return true;
    }

    bool read_scriptable_flag(uintptr_t prop) noexcept
    {
        if (!can_read(prop + Offsets::Instance::PropertyDescriptorBitFlags, sizeof(uint32_t)))
            return false;

        return (seh_read_u32(prop + Offsets::Instance::PropertyDescriptorBitFlags) & 0x10) != 0;
    }

    void write_scriptable_flag(uintptr_t prop, bool state) noexcept
    {
        if (!can_read(prop + Offsets::Instance::PropertyDescriptorBitFlags, sizeof(uint32_t)))
            return;

        uint32_t flags = seh_read_u32(prop + Offsets::Instance::PropertyDescriptorBitFlags);
        seh_write_u32(prop + Offsets::Instance::PropertyDescriptorBitFlags, (flags & ~0x10u) | (state ? 0x10u : 0));
    }

    ScopedScriptable::ScopedScriptable(lua_State* L, int udIndex, const char* propName) noexcept
    {
        if (scriptable_overrides.empty() || !L || !lua_isuserdata(L, udIndex) || !propName || !propName[0])
            return;

        uintptr_t inst = 0;
        uintptr_t prop = 0;
        if (udIndex == 1 && lua_isstring(L, 2))
        {
            if (!resolve_property(L, inst, prop) || !inst || !prop)
                return;
        }
        else
        {
            inst = seh_read_ptr(reinterpret_cast<uintptr_t>(lua_touserdata(L, udIndex)));
            if (!inst)
                return;
            prop = get_instance_prop_by_name(L, inst, propName);
            if (!prop)
                return;
        }

        auto instIt = scriptable_overrides.find(inst);
        if (instIt == scriptable_overrides.end())
            return;

        auto propIt = instIt->second.find(prop);
        if (propIt == instIt->second.end())
            return;

        const uintptr_t flagsAddr = prop + Offsets::Instance::PropertyDescriptorBitFlags;
        if (!can_read(flagsAddr, sizeof(uint32_t)))
            return;

        const uint32_t flags = seh_read_u32(flagsAddr);
        const uint32_t wanted = propIt->second ? (flags | 0x10u) : (flags & ~0x10u);
        if (wanted == flags)
            return;

        if (!seh_write_u32(flagsAddr, wanted))
            return;

        Descriptor = prop;
        OriginalFlags = flags;
        Applied = true;
    }

    ScopedScriptable::~ScopedScriptable() noexcept
    {
        if (Applied)
            seh_write_u32(Descriptor + Offsets::Instance::PropertyDescriptorBitFlags, OriginalFlags);
    }

    int get_property_type(uintptr_t prop) {
        uintptr_t ttype = seh_read_ptr(prop + ClientOffsets::Property::TypeInfo);
        if (!ttype || !Checker::CheckPointer(ttype))
            return -1;
        int type = -1;
        read_value(ttype + ClientOffsets::TypeInfo::TypeNum, type);
        return type;
    }

    uintptr_t get_property_getter(uintptr_t prop) {
        uintptr_t get_set_impl = seh_read_ptr(prop + ClientOffsets::Property::GetSet);
        if (!get_set_impl || !Checker::CheckPointer(get_set_impl))
            return 0;

        uintptr_t get_set_vft = seh_read_ptr(get_set_impl);
        if (!get_set_vft || !Checker::CheckPointer(get_set_vft))
            return 0;

        return seh_read_ptr(get_set_vft + ClientOffsets::Property::GetSetVftGetter);
    }

    uintptr_t get_property_setter(uintptr_t prop) {
        uintptr_t get_set_impl = seh_read_ptr(prop + ClientOffsets::Property::GetSet);
        if (!get_set_impl || !Checker::CheckPointer(get_set_impl))
            return 0;

        uintptr_t get_set_vft = seh_read_ptr(get_set_impl);
        if (!get_set_vft || !Checker::CheckPointer(get_set_vft))
            return 0;

        return seh_read_ptr(get_set_vft + ClientOffsets::Property::GetSetVftSetter);
    }

    int isscriptable(lua_State* L)
    {

        luaL_checktype(L, 1, LUA_TUSERDATA);
        const char* prop_name = luaL_checkstring(L, 2);

        uintptr_t inst = 0, prop = 0;
        if (!resolve_property(L, inst, prop) || !prop) {
            lua_pushboolean(L, false);
            return 1;
        }

        auto instIt = scriptable_overrides.find(inst);
        if (instIt != scriptable_overrides.end()) {
            auto propIt = instIt->second.find(prop);
            if (propIt != instIt->second.end()) {
                lua_pushboolean(L, propIt->second);
                return 1;
            }
        }

        lua_pushboolean(L, read_scriptable_flag(prop));
        return 1;
    }

    int setscriptable(lua_State* L)
    {

        luaL_checktype(L, 1, LUA_TUSERDATA);
        const char* prop_name = luaL_checkstring(L, 2);
        luaL_checktype(L, 3, LUA_TBOOLEAN);

        uintptr_t inst = 0, prop = 0;
        if (!resolve_property(L, inst, prop) || !prop) {
            lua_pushboolean(L, false);
            return 1;
        }

        bool wasScriptable = read_scriptable_flag(prop);
        auto instIt = scriptable_overrides.find(inst);
        if (instIt != scriptable_overrides.end()) {
            auto propIt = instIt->second.find(prop);
            if (propIt != instIt->second.end()) {
                wasScriptable = propIt->second;
            }
        }

        bool state = lua_toboolean(L, 3) != 0;
        scriptable_overrides[inst][prop] = state;

        lua_pushboolean(L, wasScriptable);
        return 1;
    }
}
