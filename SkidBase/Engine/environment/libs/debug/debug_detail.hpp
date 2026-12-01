#include "Debug.hpp"

#include <Engine/environment/env.hpp>
#include <Support/Utils.hpp>
#include <Engine/environment/libs/script/script.hpp>
#include <Engine/execution/execution.hpp>
#include <Engine/environment/libs/cache/cache.hpp>
#include <Engine/environment/libs/closures/closures.hpp>
#include <lapi.h>

namespace Debug
{

    int debug_getcallstack(lua_State* L);
    const char* get_upvalue_helper(lua_State* L, Closure* cl, int idx, TValue** val);
    Closure* get_closure_from_arg(lua_State* L, int idx, bool allow_c, bool pop);

    static inline Closure* header_get_function(lua_State* L, bool allowCclosure = false, bool popcl = true)
    {
        luaL_checkany(L, 1);

        if (!(lua_isfunction(L, 1) || lua_isnumber(L, 1)))
        {
            luaL_argerror(L, 1, "function or number");
        }

        int level = 0;
        if (lua_isnumber(L, 1))
        {
            level = lua_tointeger(L, 1);

            if (level <= 0)
            {
                luaL_argerror(L, 1, "level out of range");
            }
        }
        else if (lua_isfunction(L, 1))
        {
            level = -lua_gettop(L);
        }

        lua_Debug ar;
        if (!lua_getinfo(L, level, "f", &ar))
        {
            luaL_argerror(L, 1, "invalid level");
        }

        if (!lua_isfunction(L, -1))
            luaL_argerror(L, 1, "level does not point to a function");
        if (lua_iscfunction(L, -1) && !allowCclosure)
            luaL_argerror(L, 1, "level points to c function");

        if (!allowCclosure && lua_iscfunction(L, -1))
        {
            luaL_argerror(L, 1, "luau function expected");
        }

        auto function = clvalue(luaA_toobject(L, -1));
        if (popcl)
            lua_pop(L, 1);

        return function;
    }

    static inline const char* aux_upvalue_2(Closure* f, int n, TValue** val)
    {
        if (f->isC)
        {
            if (!(1 <= n && n <= f->nupvalues))
                return NULL;
            *val = &f->c.upvals[n - 1];
            return "";
        }
        else
        {
            Proto* p = f->l.p;
            if (!(1 <= n && n <= p->nups))
                return NULL;
            TValue* r = &f->l.uprefs[n - 1];
            *val = ttisupval(r) ? upvalue(r)->v : r;
            if (!(1 <= n && n <= p->sizeupvalues))
                return "";
            return getstr(p->upvalues[n - 1]);
        }
    }

    static inline Proto* clone_proto(lua_State* L, Proto* proto)
    {
        Proto* clone = luaF_newproto(L);

        const uint8_t clone_memcat = 0;

        clone->sizek = proto->sizek;
        clone->k = luaM_newarray(L, proto->sizek, TValue, clone_memcat);
        for (int i = 0; i < proto->sizek; ++i)
            setobj2n(L, &clone->k[i], &proto->k[i]);

        clone->sizelineinfo = proto->sizelineinfo;
        if (proto->sizelineinfo > 0)
        {
            clone->lineinfo = luaM_newarray(L, proto->sizelineinfo, uint8_t, clone_memcat);
            for (int i = 0; i < proto->sizelineinfo; ++i)
                clone->lineinfo[i] = proto->lineinfo[i];
        }
        else
        {
            clone->lineinfo = NULL;
        }

        clone->locvars = luaM_newarray(L, proto->sizelocvars, LocVar, clone_memcat);
        for (int i = 0; i < proto->sizelocvars; ++i)
        {
            const auto varname = getstr(proto->locvars[i].varname);
            const auto varname_size = strlen(varname);
            clone->locvars[i].varname = luaS_newlstr(L, varname, varname_size);
            clone->locvars[i].endpc = proto->locvars[i].endpc;
            clone->locvars[i].reg = proto->locvars[i].reg;
            clone->locvars[i].startpc = proto->locvars[i].startpc;
        }

        clone->nups = proto->nups;
        clone->sizeupvalues = proto->sizeupvalues;
        clone->sizelineinfo = proto->sizelineinfo;
        clone->linegaplog2 = proto->linegaplog2;
        clone->sizelocvars = proto->sizelocvars;
        clone->linedefined = proto->linedefined;

        if (proto->debugname)
        {
            const auto debugname = getstr(proto->debugname);
            const auto debugname_size = strlen(debugname);
            clone->debugname = luaS_newlstr(L, debugname, debugname_size);
        }

        if (proto->source)
        {
            const auto source = getstr(proto->source);
            const auto source_size = strlen(source);
            clone->source = luaS_newlstr(L, source, source_size);
        }

        clone->numparams = proto->numparams;
        clone->is_vararg = proto->is_vararg;
        clone->maxstacksize = proto->maxstacksize;
        clone->bytecodeid = proto->bytecodeid;

        std::string bytecode = Execution::CompileScript(std::string("return"));
        luau_load(L, "@cloneproto", bytecode.c_str(), bytecode.size(), 0);

        Closure* cl = clvalue(luaA_toobject(L, -1));

        clone->sizecode = cl->l.p->sizecode;
        clone->code = luaM_newarray(L, clone->sizecode, Instruction, clone_memcat);
        for (int i = 0; i < cl->l.p->sizecode; i++)
        {
            clone->code[i] = cl->l.p->code[i];
        }
        lua_pop(L, 1);

        clone->codeentry = clone->code;
        clone->debuginsn = 0;

        clone->sizep = proto->sizep;
        clone->p = luaM_newarray(L, proto->sizep, Proto*, clone_memcat);
        for (int i = 0; i < proto->sizep; ++i)
        {
            clone->p[i] = clone_proto(L, proto->p[i]);
        }

        return clone;
    }

    static inline int debug_getsafeenv(lua_State* L)
    {
        if (lua_isnoneornil(L, 1))
        {
            lua_pushboolean(L, L->gt ? L->gt->safeenv : 0);
            return 1;
        }
        if (lua_istable(L, 1))
        {
            LuaTable* t = hvalue(index2addr(L, 1));
            lua_pushboolean(L, t->safeenv);
            return 1;
        }
        if (lua_isfunction(L, 1))
        {
            Closure* cl = clvalue(index2addr(L, 1));
            lua_pushboolean(L, (cl->env && cl->env->safeenv) ? 1 : 0);
            return 1;
        }
        if (lua_isthread(L, 1))
        {
            lua_State* th = lua_tothread(L, 1);
            lua_pushboolean(L, (th->gt && th->gt->safeenv) ? 1 : 0);
            return 1;
        }
        luaL_argerror(L, 1, "expected table, function, thread, or nil");
        return 0;
    }

    static inline int debug_setsafeenv(lua_State* L)
    {
        if (lua_gettop(L) == 1 && lua_isboolean(L, 1))
        {
            lua_setsafeenv(L, LUA_GLOBALSINDEX, lua_toboolean(L, 1));
            return 0;
        }

        luaL_checktype(L, 2, LUA_TBOOLEAN);
        bool enabled = lua_toboolean(L, 2) != 0;

        if (lua_isnoneornil(L, 1))
        {
            lua_setsafeenv(L, LUA_GLOBALSINDEX, enabled ? 1 : 0);
            return 0;
        }
        if (lua_istable(L, 1))
        {
            lua_setsafeenv(L, 1, enabled ? 1 : 0);
            return 0;
        }
        if (lua_isfunction(L, 1))
        {
            Closure* cl = clvalue(index2addr(L, 1));
            if (cl->env)
                cl->env->safeenv = enabled ? 1 : 0;
            return 0;
        }
        if (lua_isthread(L, 1))
        {
            lua_State* th = lua_tothread(L, 1);
            if (th->gt)
                th->gt->safeenv = enabled ? 1 : 0;
            return 0;
        }
        luaL_argerror(L, 1, "expected table, function, thread, or nil");
        return 0;
    }
}
