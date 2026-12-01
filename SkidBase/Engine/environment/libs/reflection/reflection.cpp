#include "reflection_detail.hpp"

namespace Reflection
{

    void ResetLibraryState()
    {
        scriptable_overrides.clear();
        callback_values.clear();
    }

    void TrackCallbackValue(lua_State* L, int instanceIndex, int propertyIndex, int valueIndex)
    {
        if (!L || !lua_isuserdata(L, instanceIndex) || !lua_isstring(L, propertyIndex) ||
            !lua_isfunction(L, valueIndex))
            return;

        uintptr_t instance = 0;
        void* userdata = lua_touserdata(L, instanceIndex);
        if (!userdata || !can_read(reinterpret_cast<uintptr_t>(userdata)) ||
            !(instance = *reinterpret_cast<uintptr_t*>(userdata)))
            return;

        const char* property = lua_tostring(L, propertyIndex);
        if (!property || !property[0])
            return;

        lua_pushvalue(L, valueIndex);
        const int functionRef = lua_ref(L, -1);
        lua_pop(L, 1);
        callback_values[instance][property] = {
            functionRef,
            Shared::StateGeneration.load()
        };
    }

    void ClearTrackedCallback(lua_State* L, int instanceIndex, int propertyIndex)
    {
        if (!L || !lua_isuserdata(L, instanceIndex) || !lua_isstring(L, propertyIndex))
            return;

        uintptr_t instance = 0;
        void* userdata = lua_touserdata(L, instanceIndex);
        if (!userdata || !can_read(reinterpret_cast<uintptr_t>(userdata)) ||
            !(instance = *reinterpret_cast<uintptr_t*>(userdata)))
            return;

        const char* property = lua_tostring(L, propertyIndex);
        if (!property || !property[0])
            return;

        auto instanceIt = callback_values.find(instance);
        if (instanceIt == callback_values.end())
            return;
        instanceIt->second.erase(property);
        if (instanceIt->second.empty())
            callback_values.erase(instanceIt);
    }

    int gethiddenproperty(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TUSERDATA);
        const char* name = luaL_checkstring(L, 2);

        if (!ktable_ready())
            luaL_error(L, "gethiddenproperty: KTable address is not readable on this build");

        uintptr_t inst = 0, prop = 0;
        if (!resolve_property(L, inst, prop) || !prop)
            luaL_error(L, "unable to find property '%s'", name);

        GetSetInfo info;
        if (!read_getset_info(prop, info, false))
            luaL_error(L, "property '%s' has invalid TypeInfo/TypeNum or GetSet metadata on this build", name);
        if ((!info.Getter && !info.ReferenceGetter) || info.Getter == ClientOffsets::Property::ValueGetUnavailable ||
            info.ReferenceGetter == ClientOffsets::Property::ValueGetUnavailable)
            luaL_error(L, "property '%s' has no available getter", name);
        const auto bridge = property_bridge(info.Type, false);
        const uintptr_t getter = info.Getter ? info.Getter : info.ReferenceGetter;
        if (!bridge || !client_function(getter))
            luaL_error(L, "property '%s' has an unsupported type or invalid getter", name);

        const bool wasScriptable = query_is_scriptable(L, 1, 2);
        const bool hidden = !wasScriptable;
        int status = LUA_OK;
        {
            std::lock_guard<std::recursive_mutex> lock(hidden_property_mutex);
            ScriptableRestoreGuard scriptableGuard(L, 1, 2, wasScriptable, inst, prop);
            HiddenFlagGuard guard(prop);
            if (!guard.Ready)
            {
                lua_pushstring(L, "cannot enable the descriptor's scriptable flag");
                status = LUA_ERRRUN;
            }
            else
            {
                lua_pushcfunction(L, bridge, "gethiddenproperty_get");
                lua_pushvalue(L, 1);
                lua_pushstring(L, get_property_name(prop));
                status = lua_pcall(L, 2, 1, 0);
            }
        }

        if (status != LUA_OK)
        {
            const char* message = lua_tostring(L, -1);
            luaL_error(L, "failed to read property '%s': %s", name, message ? message : "unknown error");
        }

        lua_pushboolean(L, hidden);
        return 2;
    }

    int sethiddenproperty(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TUSERDATA);
        const char* name = luaL_checkstring(L, 2);
        luaL_checkany(L, 3);

        if (!ktable_ready())
            luaL_error(L, "sethiddenproperty: KTable address is not readable on this build");

        uintptr_t inst = 0, prop = 0;
        if (!resolve_property(L, inst, prop) || !prop)
            luaL_error(L, "unable to find property '%s'", name);

        GetSetInfo info;
        if (!read_getset_info(prop, info, true))
            luaL_error(L, "property '%s' has invalid TypeInfo/TypeNum or GetSet metadata on this build", name);
        if (!info.Setter || info.Setter == ClientOffsets::Property::ValueSetUnavailable)
            luaL_error(L, "property '%s' has no available setter", name);
        const auto bridge = property_bridge(info.Type, true);
        if (!bridge || !client_function(info.Setter))
            luaL_error(L, "property '%s' has an unsupported type or invalid setter", name);

        const bool wasScriptable = query_is_scriptable(L, 1, 2);
        const bool hidden = !wasScriptable;
        int status = LUA_OK;
        {
            std::lock_guard<std::recursive_mutex> lock(hidden_property_mutex);
            ScriptableRestoreGuard scriptableGuard(L, 1, 2, wasScriptable, inst, prop);
            HiddenFlagGuard guard(prop);
            if (!guard.Ready)
            {
                lua_pushstring(L, "cannot enable the descriptor's scriptable flag");
                status = LUA_ERRRUN;
            }
            else
            {
                lua_pushcfunction(L, bridge, "sethiddenproperty_set");
                lua_pushvalue(L, 1);
                lua_pushstring(L, get_property_name(prop));
                lua_pushvalue(L, 3);
                status = lua_pcall(L, 3, 0, 0);
            }
        }

        if (status != LUA_OK)
        {
            const char* message = lua_tostring(L, -1);
            luaL_error(L, "failed to set property '%s': %s", name, message ? message : "unknown error");
        }

        lua_pushboolean(L, hidden);
        return 1;
    }

    int gethiddenproperties(lua_State* L)
    {

        luaL_checktype(L, 1, LUA_TUSERDATA);

        void* userdata = lua_touserdata(L, 1);
        if (!userdata || !can_read(reinterpret_cast<uintptr_t>(userdata)))
        {
            lua_newtable(L);
            return 1;
        }

        uintptr_t inst = *reinterpret_cast<uintptr_t*>(userdata);
        if (!inst)
        {
            lua_newtable(L);
            return 1;
        }

        std::vector<uintptr_t> all_props = get_all_properties_for_instance(inst);

        lua_newtable(L);
        int result_table = lua_gettop(L);
        std::unordered_set<std::string> added;

        for (uintptr_t prop_desc : all_props)
        {
            const char* prop_name = get_property_name(prop_desc);
            if (!prop_name || !prop_name[0])
                continue;

            if (added.find(prop_name) != added.end())
                continue;

            bool is_scriptable = read_scriptable_flag(prop_desc);
            if (is_scriptable)
                continue;

            added.insert(prop_name);

            lua_pushcfunction(L, gethiddenproperty, "gethiddenproperty");
            lua_pushvalue(L, 1);
            lua_pushstring(L, prop_name);

            if (lua_pcall(L, 2, 2, 0) == LUA_OK)
            {
                bool is_hidden = lua_toboolean(L, -1);
                lua_pop(L, 1);

                if (!lua_isnil(L, -1))
                {
                    lua_setfield(L, result_table, prop_name);
                }
                else
                {
                    lua_pop(L, 1);
                }
            }
            else
            {
                lua_pop(L, 1);
            }
        }

        return 1;
    }

    int getproperties(lua_State* L)
    {

        luaL_checktype(L, 1, LUA_TUSERDATA);

        void* userdata = lua_touserdata(L, 1);
        if (!userdata || !can_read(reinterpret_cast<uintptr_t>(userdata)))
        {
            lua_newtable(L);
            return 1;
        }

        uintptr_t inst = *reinterpret_cast<uintptr_t*>(userdata);
        if (!inst)
        {
            lua_newtable(L);
            return 1;
        }

        std::vector<uintptr_t> all_props = get_all_properties_for_instance(inst);

        lua_newtable(L);
        int result_table = lua_gettop(L);
        std::unordered_set<std::string> added;

        for (uintptr_t prop_desc : all_props)
        {
            const char* prop_name = get_property_name(prop_desc);
            if (!prop_name || !prop_name[0])
                continue;

            if (added.find(prop_name) != added.end())
                continue;
            added.insert(prop_name);

            int top = lua_gettop(L);
            lua_pushcfunction(L, protected_getfield, "getproperties_field");
            lua_pushvalue(L, 1);
            lua_pushstring(L, prop_name);
            if (lua_pcall(L, 2, 1, 0) == LUA_OK)
            {
                if (!lua_isnil(L, -1))
                {
                    lua_setfield(L, result_table, prop_name);
                }
                else
                {
                    lua_pop(L, 1);
                }
            }
            else
            {
                lua_settop(L, top);
            }
        }

        return 1;
    }

    int getcallbackvalue(lua_State* L)
    {

        luaL_checktype(L, 1, LUA_TUSERDATA);
        luaL_checktype(L, 2, LUA_TSTRING);

        uintptr_t TrackedInstance = 0;
        void* Userdata = lua_touserdata(L, 1);

        if (Userdata)
            read_value(reinterpret_cast<uintptr_t>(Userdata), TrackedInstance);

        const char* PropertyName = lua_tostring(L, 2);

        if (TrackedInstance && PropertyName)
        {
            const auto InstanceIt = callback_values.find(TrackedInstance);

            if (InstanceIt != callback_values.end())
            {
                const auto CallbackIt = InstanceIt->second.find(PropertyName);

                if (CallbackIt != InstanceIt->second.end() && CallbackIt->second.Generation == Shared::StateGeneration.load())
                {
                    lua_rawgeti(L, LUA_REGISTRYINDEX, CallbackIt->second.FunctionRef);

                    if (lua_isfunction(L, -1))
                        return 1;

                    lua_pop(L, 1);
                }
            }
        }

        uintptr_t Instance = 0;
        uintptr_t Descriptor = 0;

        if (!resolve_property(L, Instance, Descriptor))
            luaL_argerror(L, 2, "callback property does not exist");

        int32_t RelativeOffset = 0;

        if (!read_value(Descriptor + Offsets::Properties::CallbackOffsetInDescriptor, RelativeOffset) || RelativeOffset == 0)
        {

            luaL_argerror(L, 2, "property is not a callback");
            return 0;
        }

        uintptr_t Holder = static_cast<std::uintptr_t>(static_cast<std::intptr_t>(Instance) + static_cast<std::intptr_t>(RelativeOffset));

        uintptr_t CurrentGlobal = 0;

        uintptr_t Owner = 0;
        uintptr_t Callback = 0;
        uintptr_t CallbackContext = 0;
        uintptr_t LiveThreadRef = 0;
        uintptr_t CallbackThread = 0;
        uintptr_t CallbackGlobal = 0;
        uint32_t FunctionRef = 0;

        if (!read_value(Holder + Offsets::Properties::CallbackOwnerOffset, Owner) || !Owner ||
            !read_value(Owner + ClientOffsets::CallbackChain::CaptureObject, Callback) || !Callback ||
            !read_value(Callback + ClientOffsets::CallbackChain::CaptureContext, CallbackContext) || !CallbackContext ||
            !read_value(CallbackContext + ClientOffsets::CallbackChain::ContextLiveRef, LiveThreadRef) || !LiveThreadRef ||
            !read_value(LiveThreadRef + Offsets::Properties::CallbackThreadOffset, CallbackThread) || !CallbackThread ||
            !read_value(CallbackThread + Offsets::Properties::LuaStateGlobalOffset, CallbackGlobal) ||
            !read_value(reinterpret_cast<uintptr_t>(L) + Offsets::Properties::LuaStateGlobalOffset, CurrentGlobal) ||
            CallbackGlobal != CurrentGlobal ||
            !read_value(LiveThreadRef + Offsets::Properties::FunctionRefIdOffset, FunctionRef) || FunctionRef == 0 || FunctionRef > 0x1000000)
        {
            lua_pushnil(L);
            return 1;
        }

        lua_rawgeti(L, LUA_REGISTRYINDEX, static_cast<int>(FunctionRef));
        if (!lua_isfunction(L, -1))
        {
            lua_pop(L, 1);
            lua_pushnil(L);
        }

        return 1;
    }

    int setcallbackvalue(lua_State* L)
    {

        luaL_checktype(L, 1, LUA_TUSERDATA);
        const char* prop = luaL_checkstring(L, 2);
        luaL_checktype(L, 3, LUA_TFUNCTION);

        int top = lua_gettop(L);
        lua_pushstring(L, "__callbacks");
        lua_rawget(L, LUA_REGISTRYINDEX);
        if (lua_isnil(L, -1))
        {
            lua_pop(L, 1);
            lua_newtable(L);

            lua_newtable(L);
            lua_pushstring(L, "k");
            lua_setfield(L, -2, "__mode");
            lua_setmetatable(L, -2);

            lua_pushstring(L, "__callbacks");
            lua_pushvalue(L, -2);
            lua_rawset(L, LUA_REGISTRYINDEX);
        }

        lua_pushvalue(L, 1);
        lua_rawget(L, -2);
        if (lua_isnil(L, -1))
        {
            lua_pop(L, 1);
            lua_newtable(L);

            lua_pushvalue(L, 1);
            lua_pushvalue(L, -2);
            lua_rawset(L, -4);
        }

        lua_pushstring(L, prop);
        lua_pushvalue(L, 3);
        lua_rawset(L, -3);

        TrackCallbackValue(L, 1, 2, 3);

        lua_settop(L, top);
        return 0;
    }

    int getpcd(lua_State* L)
    {

        luaL_checktype(L, 1, LUA_TUSERDATA);

        lua_pushstring(L, "PhysicalConfigData");

        return gethiddenproperty(L);
    }

    int getbspval(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TUSERDATA);
        if (lua_gettop(L) < 2 || lua_isnil(L, 2))
        {
            lua_settop(L, 1);
            lua_pushstring(L, "PhysicalConfigData");
        }
        else
        {
            luaL_checktype(L, 2, LUA_TSTRING);
            lua_settop(L, 2);
        }

        int ret = gethiddenproperty(L);
        if (ret >= 1 && lua_isstring(L, -ret))
        {
            int valIdx = lua_gettop(L) - ret + 1;
            lua_getglobal(L, "base64encode");
            if (lua_isfunction(L, -1))
            {
                lua_pushvalue(L, valIdx);
                if (lua_pcall(L, 1, 1, 0) == LUA_OK)
                {
                    lua_replace(L, valIdx);
                }
                else
                {
                    lua_pop(L, 1);
                }
            }
            else
            {
                lua_pop(L, 1);
            }
        }
        return ret;
    }

    int getreferencedby(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TUSERDATA);
        void* targetPtr = *static_cast<void**>(lua_touserdata(L, 1));

        lua_newtable(L);
        int resultIdx = lua_gettop(L);

        struct RefCtx {
            lua_State* L;
            void* targetPtr;
            int resultIdx;
            int count;
        } ctx{ L, targetPtr, resultIdx, 0 };

        auto oldThreshold = L->global->GCthreshold;
        L->global->GCthreshold = SIZE_MAX;

        luaM_visitgco(L, &ctx, [](void* rawCtx, lua_Page*, GCObject* gco) -> bool {
            auto* c = static_cast<RefCtx*>(rawCtx);
            if (isdead(c->L->global, gco))
                return false;

            if (gco->gch.tt == LUA_TTABLE)
            {
                LuaTable* t = gco2h(gco);
                bool found = false;

                for (int i = 0; i < t->sizearray && !found; ++i)
                {
                    const TValue* v = &t->array[i];
                    if (ttisuserdata(v))
                    {
                        void* ud = uvalue(v)->data;
                        if (ud && *static_cast<void**>(ud) == c->targetPtr)
                            found = true;
                    }
                }

                int nodeCount = sizenode(t);
                for (int i = 0; i < nodeCount && !found; ++i)
                {
                    const LuaNode* n = &t->node[i];
                    if (ttisnil(&n->val))
                        continue;

                    if (ttisuserdata(&n->val))
                    {
                        void* ud = uvalue(&n->val)->data;
                        if (ud && *static_cast<void**>(ud) == c->targetPtr)
                            found = true;
                    }
                    else if (ttisuserdata(&n->key))
                    {
                        void* ud = uvalue(&n->key)->data;
                        if (ud && *static_cast<void**>(ud) == c->targetPtr)
                            found = true;
                    }
                }

                if (found)
                {
                    TValue* top = c->L->top;
                    sethvalue(c->L, top, t);
                    c->L->top++;
                    if (!lua_rawequal(c->L, -1, c->resultIdx))
                        lua_rawseti(c->L, c->resultIdx, ++c->count);
                    else
                        lua_pop(c->L, 1);
                }
            }
            return false;
        });

        L->global->GCthreshold = oldThreshold;
        return 1;
    }

    void register_lib(lua_State* L)
    {
        if (!L) return;
        Runtime->make_global(L, "getpcd", getpcd, Reflection::funcnameinc++);
        Runtime->make_global(L, "getpcdprop", getpcd, Reflection::funcnameinc++);
        Runtime->make_global(L, "getbspval", getbspval, Reflection::funcnameinc++);
        Runtime->make_global(L, "getreferencedby", getreferencedby, Reflection::funcnameinc++);
        Runtime->make_global(L, "getreferences", getreferencedby, Reflection::funcnameinc++);
        Runtime->make_global(L, "isscriptable", isscriptable, Reflection::funcnameinc++);
        Runtime->make_global(L, "isscriptable", isscriptable, Reflection::funcnameinc++);
        Runtime->make_global(L, "is_scriptable", isscriptable, Reflection::funcnameinc++);

        Runtime->make_global(L, "setscriptable", setscriptable, Reflection::funcnameinc++);
        Runtime->make_global(L, "set_scriptable", setscriptable, Reflection::funcnameinc++);

       Runtime->make_global(L, "gethiddenproperty", gethiddenproperty, Reflection::funcnameinc++);
       Runtime->make_global(L, "get_hidden_property", gethiddenproperty, Reflection::funcnameinc++);
       Runtime->make_global(L, "gethiddenprop", gethiddenproperty, Reflection::funcnameinc++);
        Runtime->make_global(L, "get_hidden_prop", gethiddenproperty, Reflection::funcnameinc++);

       Runtime->make_global(L, "sethiddenproperty", sethiddenproperty, Reflection::funcnameinc++);
        Runtime->make_global(L, "set_hidden_property", sethiddenproperty, Reflection::funcnameinc++);
        Runtime->make_global(L, "sethiddenprop", sethiddenproperty, Reflection::funcnameinc++);
        Runtime->make_global(L, "set_hidden_prop", sethiddenproperty, Reflection::funcnameinc++);

        Runtime->make_global(L, "gethiddenproperties", gethiddenproperties, Reflection::funcnameinc++);
        Runtime->make_global(L, "get_hidden_properties", gethiddenproperties, Reflection::funcnameinc++);

        Runtime->make_global(L, "getproperties", getproperties, Reflection::funcnameinc++);
        Runtime->make_global(L, "get_properties", getproperties, Reflection::funcnameinc++);

        Runtime->make_global(L, "getcallbackvalue", getcallbackvalue, Reflection::funcnameinc++);
        Runtime->make_global(L, "get_callback_value", getcallbackvalue, Reflection::funcnameinc++);
        Runtime->make_global(L, "getcallbackmember", getcallbackvalue, Reflection::funcnameinc++);
        Runtime->make_global(L, "get_callback_member", getcallbackvalue, Reflection::funcnameinc++);

        Runtime->make_global(L, "setcallbackvalue", setcallbackvalue, Reflection::funcnameinc++);
        Runtime->make_global(L, "set_callback_value", setcallbackvalue, Reflection::funcnameinc++);
        Runtime->make_global(L, "setcallbackmember", setcallbackvalue, Reflection::funcnameinc++);
        Runtime->make_global(L, "set_callback_member", setcallbackvalue, Reflection::funcnameinc++);
    }
}
