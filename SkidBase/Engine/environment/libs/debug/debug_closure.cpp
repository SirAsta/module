#include "debug_detail.hpp"

namespace Debug
{

    int debug_getupvalues(lua_State* L)
    {
        Closure* cl = get_closure_from_arg(L, 1, true, true);
        if (!cl) { lua_createtable(L, 0, 0); return (1); }

        if (cl->isC)
        {
            luaL_argerror(L, 1, "Lua closure expected, got C closure");
            return 0;
        }

        Proto* p = cl->l.p;
        int nups = cl->nupvalues;
        if (p && p->nups > nups) nups = p->nups;
        if (p && p->sizeupvalues > nups) nups = p->sizeupvalues;
        if (nups > cl->nupvalues) nups = cl->nupvalues;

        if (nups <= 0)
        {
            lua_createtable(L, 0, 0);
            return (1);
        }

        lua_createtable(L, nups, 0);
        luaC_threadbarrier(L);

        for (int i = 1; i <= nups; i++)
        {
            TValue* val = nullptr;
            const char* name = get_upvalue_helper(L, cl, i, &val);
            if (name && val)
                luaA_pushobject(L, val);
            else
                lua_pushnil(L);
            lua_rawseti(L, -2, i);
        }
        return (1);
    }

    int debug_getupvalue(lua_State* L)
    {
        const int nargs = lua_gettop(L);
        if (nargs < 2 || nargs > 2)
            luaL_argerror(L, 2, "wrong number of arguments");
        luaL_checktype(L, 2, LUA_TNUMBER);

        Closure* cl = get_closure_from_arg(L, 1, true, true);
        if (!cl) { lua_pushnil(L); return (1); }

        int nups = cl->nupvalues;
        if (!cl->isC)
        {
            Proto* p = cl->l.p;
            if (p && p->nups > nups) nups = p->nups;
            if (p && p->sizeupvalues > nups) nups = p->sizeupvalues;
            if (nups > cl->nupvalues) nups = cl->nupvalues;
        }

        const int idx = lua_tointeger(L, 2);
        if (idx < 1 || idx > nups)
        {
            luaL_error(L, "index out of range");
            return (0);
        }

        TValue* val = nullptr;
        const char* name = get_upvalue_helper(L, cl, idx, &val);
        if (!name || !val) { lua_pushnil(L); return (1); }

        luaC_threadbarrier(L);
        luaA_pushobject(L, val);
        return (1);
    }

    int debug_setupvalue(lua_State* L)
    {

        const auto Func = header_get_function(L, false, false);
        const auto idx = lua_tointeger(L, 2);

        if (Func->nupvalues <= 0)
        {
            luaL_argerror(L, 1, "function has no upvalues");
        }

        if (!(idx >= 1 && idx <= Func->nupvalues))
        {
            luaL_argerror(L, 2, "index out of range");
        }

        lua_pushvalue(L, 3);
        lua_setupvalue(L, -2, idx);
        return 1;
    }

    int debug_getconstants(lua_State* L)
    {

        const auto Func = header_get_function(L);
        const auto p = (Proto*)Func->l.p;

        lua_createtable(L, p->sizek, 0);

        for (int i = 0; i < p->sizek; i++)
        {
            TValue k = p->k[i];

            if (k.tt == LUA_TNIL || k.tt == LUA_TFUNCTION || k.tt == LUA_TTABLE)
            {
                lua_pushnil(L);
            }
            else
            {
                luaC_threadbarrier(L);
                luaA_pushvalue(L, &k);
            }
            lua_rawseti(L, -2, i + 1);
        }

        return 1;
    }

    int debug_getconstant(lua_State* L)
    {

        const auto Func = header_get_function(L);
        const auto idx = luaL_checkinteger(L, 2);
        const auto p = (Proto*)Func->l.p;

        const auto level = -lua_gettop(L);

        if (p->sizek <= 0)
        {
            luaL_argerror(L, 1, "function has no constants");
        }

        lua_Debug ar;
        if (!lua_getinfo(L, level, "f", &ar))
            luaL_error(L, "invalid level");

        if (!(idx >= 1 && idx <= p->sizek))
        {
            luaL_argerror(L, 2, "index out of range");
        }

        const auto k = &p->k[idx - 1];

        if (k->tt == LUA_TNIL || k->tt == LUA_TTABLE || k->tt == LUA_TFUNCTION)
        {
            lua_pushnil(L);
            return 1;
        }

        luaA_pushvalue(L, k);
        return 1;
    }

    int debug_setconstant(lua_State* L)
    {

        luaL_checkany(L, 3);

        const auto Func = header_get_function(L);
        const auto idx = luaL_checkinteger(L, 2);
        const auto p = (Proto*)Func->l.p;

        if (p->sizek <= 0)
        {
            luaL_argerror(L, 1, "function has no constants");
        }

        if (!(idx >= 1 && idx <= p->sizek))
        {
            luaL_argerror(L, 2, "index out of range");
        }

        TValue* k = &p->k[idx - 1];

        if (k->tt == LUA_TFUNCTION || k->tt == LUA_TTABLE)
        {
            return 0;
        }
        else
        {
            if (k->tt == luaA_toobject(L, 3)->tt)
            {
                setobj2s(L, k, luaA_toobject(L, 3));
            }
        }

        return 0;
    }

    int debug_getprotos(lua_State* L)
    {

        Closure* Func = header_get_function(L);
        bool active = !lua_isnoneornil(L, 2) ? (lua_toboolean(L, 2) != 0) : false;
        Proto* p = (Proto*)Func->l.p;
        lua_createtable(L, p->sizep, 0);
        if (!active) {
            for (int i = 0; i < p->sizep; i++) {
                Proto* proto = p->p[i];
                Proto* cloned = clone_proto(L, proto);
                Closure* pcl = luaF_newLclosure(L, proto->nups, Func->env, cloned ? cloned : proto);
                luaC_threadbarrier(L);
                setclvalue(L, L->top, pcl); L->top++;
                lua_rawseti(L, -2, i + 1);
            }
        }
        else {
            for (int i = 0; i < p->sizep; i++) {
                Proto* proto = p->p[i];
                Closure* pcl = luaF_newLclosure(L, proto->nups, Func->env, proto);
                luaC_threadbarrier(L);
                setclvalue(L, L->top, pcl); L->top++;
                lua_rawseti(L, -2, i + 1);
            }
        }
        return 1;
    }

    int debug_getproto(lua_State* L)
    {

        luaL_checkany(L, 1);

        const int index = static_cast<int>(luaL_checkinteger(L, 2));
        const bool active = luaL_optboolean(L, 3, false);

        Closure* parentClosure = nullptr;

        if (lua_isfunction(L, 1))
        {
            parentClosure = clvalue(luaA_toobject(L, 1));

            if (!parentClosure || parentClosure->isC)
                luaL_argerror(L, 1, "Lua function expected");
        }
        else if (lua_isnumber(L, 1))
        {
            const int level = static_cast<int>(luaL_checkinteger(L, 1));

            if (level <= 0)
                luaL_argerror(L, 1, "stack level must be positive");

            lua_Debug ar{};

            if (!lua_getinfo(L, level, "f", &ar))
                luaL_argerror(L, 1, "stack level out of bounds");

            if (!lua_isfunction(L, -1))
            {
                lua_pop(L, 1);
                luaL_argerror(L, 1, "stack level does not contain a function");
            }

            if (lua_iscfunction(L, -1))
            {
                lua_pop(L, 1);
                luaL_argerror(L, 1, "Lua function expected");
            }

            parentClosure = clvalue(luaA_toobject(L, -1));
            lua_pop(L, 1);
        }
        else
        {
            luaL_argerror(L, 1, "function or stack level expected");
        }

        if (!parentClosure || parentClosure->isC || !parentClosure->l.p)
            luaL_argerror(L, 1, "invalid Lua function");

        Proto* parentProto = parentClosure->l.p;

        if (index < 1 || index > parentProto->sizep || !parentProto->p)
            luaL_argerror(L, 2, "index out of bounds");

        Proto* wantedProto = parentProto->p[index - 1];

        if (!wantedProto)
            luaL_argerror(L, 2, "proto is unavailable");

        if (!active)
        {
            Proto* clonedProto = clone_proto(L, wantedProto);

            if (!clonedProto)
                luaL_error(L, "failed to clone proto");

            luaD_checkstack(L, 1);

            Closure* result = luaF_newLclosure(
                L,
                parentClosure->nupvalues,
                L->gt,
                clonedProto
            );

            if (!result)
                luaL_error(L, "failed to create proto closure");

            setclvalue(L, L->top, result);
            incr_top(L);
            luaC_threadbarrier(L);

            return 1;
        }

        lua_newtable(L);
        const int outputTable = lua_gettop(L);
        int outputCount = 0;

        lua_pushcfunction(L, Script::getgc, "debug.getproto.internal_getgc");
        lua_pushboolean(L, true);

        if (lua_pcall(L, 1, 1, 0) != LUA_OK)
        {
            const char* error = lua_tostring(L, -1);
            luaL_error(L, "internal getgc failed: %s", error ? error : "unknown error");
        }

        if (!lua_istable(L, -1))
        {
            lua_pop(L, 1);
            luaL_error(L, "internal getgc did not return a table");
        }

        const int gcTable = lua_gettop(L);
        const int objectCount = static_cast<int>(lua_objlen(L, gcTable));

        for (int i = 1; i <= objectCount; ++i)
        {
            lua_rawgeti(L, gcTable, i);

            if (lua_isfunction(L, -1) && !lua_iscfunction(L, -1))
            {
                Closure* candidate = clvalue(luaA_toobject(L, -1));

                if (candidate && !candidate->isC && candidate->l.p == wantedProto)
                {
                    lua_pushvalue(L, -1);
                    lua_rawseti(L, outputTable, ++outputCount);
                }
            }

            lua_pop(L, 1);
        }

        lua_pop(L, 1);

        return 1;
    }
}
