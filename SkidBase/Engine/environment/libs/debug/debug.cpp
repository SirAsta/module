#include "debug_detail.hpp"

namespace Debug
{

    const char* get_upvalue_helper(lua_State* L, Closure* cl, int idx, TValue** val)
    {
        if (!cl || !val) return nullptr;
        *val = nullptr;

        if (cl->isC)
        {
            if (idx < 1 || idx > cl->nupvalues) return nullptr;
            *val = &cl->c.upvals[idx - 1];
            return "";
        }

        Proto* p = cl->l.p;
        if (!p) return nullptr;

        int nups = cl->nupvalues;
        if (p && p->nups > nups) nups = p->nups;
        if (p && p->sizeupvalues > nups) nups = p->sizeupvalues;
        if (nups > cl->nupvalues) nups = cl->nupvalues;

        if (idx < 1 || idx > nups) return nullptr;

        TValue* r = &cl->l.uprefs[idx - 1];

        if (ttisupval(r))
        {
            UpVal* uv = upvalue(r);
            if (!uv || !uv->v) return nullptr;
            *val = uv->v;
        }
        else
        {
            *val = r;
        }

        if (p->upvalues && idx <= p->sizeupvalues)
        {
            TString* name = p->upvalues[idx - 1];
            if (name) return getstr(name);
        }

        return "";
    }

    Closure* get_closure_from_arg(lua_State* L, int idx, bool allow_c, bool pop)
    {
        luaL_checkany(L, idx);
        const int t = lua_type(L, idx);

        if (t == LUA_TFUNCTION)
        {
            if (!allow_c && lua_iscfunction(L, idx))
            {
                luaL_error(L, "Lua function expected; C closures are not supported");
                return nullptr;
            }
            const TValue* tv = luaA_toobject(L, idx);
            return tv ? clvalue(tv) : nullptr;
        }

        if (t == LUA_TNUMBER)
        {
            const int level = lua_tointeger(L, idx);
            if (level < 1)
            {
                luaL_error(L, "level must be positive");
                return nullptr;
            }

            lua_Debug ar;
            if (!lua_getinfo(L, level, "f", &ar))
            {
                luaL_error(L, "invalid level");
                return nullptr;
            }

            if (!lua_isfunction(L, -1))
            {
                lua_pop(L, 1);
                luaL_error(L, "level does not point to a function");
                return nullptr;
            }

            if (!allow_c && lua_iscfunction(L, -1))
            {
                lua_pop(L, 1);
                luaL_error(L, "Lua function expected; C closures are not supported");
                return nullptr;
            }

            const TValue* tv = luaA_toobject(L, -1);
            Closure* result = tv ? clvalue(tv) : nullptr;
            if (pop) lua_pop(L, 1);
            return result;
        }

        luaL_typeerror(L, idx, "function or number");
        return nullptr;
    }

    int debug_getregistry(lua_State* L)
    {

        lua_pushvalue(L, LUA_REGISTRYINDEX);
        return 1;
    }

    void ResetLibraryState()
    {

    }

    void register_lib(lua_State* L)
    {
        funcnameinc = 0;

        debug_library::initialize(L);
    }

}

void debug_library::initialize(lua_State* L)
{

    lua_newtable(L);
    const int newDebugIdx = lua_gettop(L);

    lua_getglobal(L, "debug");
    if (lua_istable(L, -1))
    {
        lua_pushnil(L);
        while (lua_next(L, -2) != 0)
        {
            lua_pushvalue(L, -2);
            lua_insert(L, -2);
            lua_settable(L, newDebugIdx);
        }
    }

    lua_pop(L, 1);

    lua_setreadonly(L, -1, false);

   Runtime->make_table_function(L, "getproto", Debug::debug_getproto, Debug::funcnameinc++);
    Runtime->make_table_function(L, "getprotos", Debug::debug_getprotos, Debug::funcnameinc++);
    Runtime->make_table_function(L, "getstack", Debug::debug_getstack, Debug::funcnameinc++);
    Runtime->make_table_function(L, "getinfo", Debug::debug_getinfo, Debug::funcnameinc++);
    Runtime->make_table_function(L, "getupvalue", Debug::debug_getupvalue, Debug::funcnameinc++);
    Runtime->make_table_function(L, "getupvalues", Debug::debug_getupvalues, Debug::funcnameinc++);
    Runtime->make_table_function(L, "getconstant", Debug::debug_getconstant, Debug::funcnameinc++);
    Runtime->make_table_function(L, "getconstants", Debug::debug_getconstants, Debug::funcnameinc++);
    Runtime->make_table_function(L, "setconstant", Debug::debug_setconstant, Debug::funcnameinc++);
    Runtime->make_table_function(L, "setstack", Debug::debug_setstack, Debug::funcnameinc++);
    Runtime->make_table_function(L, "setupvalue", Debug::debug_setupvalue, Debug::funcnameinc++);
    Runtime->make_table_function(L, "getregistry", Debug::debug_getregistry, Debug::funcnameinc++);
    Runtime->make_table_function(L, "getsafeenv", Debug::debug_getsafeenv, Debug::funcnameinc++);
    Runtime->make_table_function(L, "isuntouched", Debug::debug_getsafeenv, Debug::funcnameinc++);
    Runtime->make_table_function(L, "setsafeenv", Debug::debug_setsafeenv, Debug::funcnameinc++);
    Runtime->make_table_function(L, "setuntouched", Debug::debug_setsafeenv, Debug::funcnameinc++);
    Runtime->make_table_function(L, "setname", Closures::setname, Debug::funcnameinc++);
    Runtime->make_table_function(L, "setinfo", Debug::debug_setinfo, Debug::funcnameinc++);
    Runtime->make_table_function(L, "validlevel", Debug::debug_validlevel, Debug::funcnameinc++);
    Runtime->make_table_function(L, "isvalidlevel", Debug::debug_validlevel, Debug::funcnameinc++);
    Runtime->make_table_function(L, "getcallstack", Debug::debug_getcallstack, Debug::funcnameinc++);
    Runtime->make_global(L, "setstack", Debug::debug_setstack, Debug::funcnameinc++);
    Runtime->make_global(L, "getstack", Debug::debug_getstack, Debug::funcnameinc++);
    Runtime->make_global(L, "getconstant", Debug::debug_getconstant, Debug::funcnameinc++);
    Runtime->make_global(L, "setconstant", Debug::debug_setconstant, Debug::funcnameinc++);
    Runtime->make_global(L, "getconstants", Debug::debug_getconstants, Debug::funcnameinc++);
    Runtime->make_global(L, "getproto", Debug::debug_getproto, Debug::funcnameinc++);
    Runtime->make_global(L, "getprotos", Debug::debug_getprotos, Debug::funcnameinc++);
    Runtime->make_global(L, "getupvalue", Debug::debug_getupvalue, Debug::funcnameinc++);
    Runtime->make_global(L, "setupvalue", Debug::debug_setupvalue, Debug::funcnameinc++);
    Runtime->make_global(L, "getupvalues", Debug::debug_getupvalues, Debug::funcnameinc++);
    Runtime->make_global(L, "getinfo", Debug::debug_getinfo, Debug::funcnameinc++);

    lua_setreadonly(L, -1, true);
    lua_setglobal(L, "debug");
}
