#include "debug_detail.hpp"

namespace Debug
{

    bool is_internal_stack_frame(CallInfo* ci)
    {
        if (!ci || !ci->func || !ttisfunction(ci->func))
            return true;

        Closure* closure = clvalue(ci->func);
        if (!closure)
            return true;

        if (closure->isC)
        {
            const char* debugName = closure->c.debugname ? getstr(closure->c.debugname) : nullptr;
            return debugName &&
                (strcmp(debugName, "hookfunction") == 0 ||
                    strcmp(debugName, "newcclosure") == 0 ||
                    strcmp(debugName, "__skid_hookfunction_dispatch") == 0);
        }

        Proto* proto = closure->l.p;
        const char* source = proto && proto->source ? getstr(proto->source) : nullptr;
        return source && strcmp(source, "=hookfunction") == 0;
    }

    CallInfo* resolve_visible_stack_level(lua_State* target, int level)
    {
        if (!target || level <= 0)
            return nullptr;

        int visibleLevel = 0;
        for (CallInfo* ci = target->ci; ci > target->base_ci;)
        {
            --ci;

            if (is_internal_stack_frame(ci))
                continue;

            if (++visibleLevel == level)
                return ci;
        }

        return nullptr;
    }

    int stack_frame_size(lua_State* target, CallInfo* ci, Closure* closure)
    {
        if (!target || !ci || !ci->base)
            return 0;

        int size = 0;
        if (closure && !closure->isC && closure->l.p)
            size = closure->l.p->maxstacksize;

        if (size <= 0 && ci->top && ci->top > ci->base)
            size = static_cast<int>(ci->top - ci->base);

        if (size <= 0 && target->top > ci->base)
            size = static_cast<int>(target->top - ci->base);

        const int stackAvailable = static_cast<int>((target->stack + target->stacksize) - ci->base);
        if (stackAvailable < size)
            size = stackAvailable;

        return size > 0 ? size : 0;
    }

    bool resolve_stack_target(lua_State* L, int argPos, int& out_level, CallInfo*& out_ci, Closure*& out_cl)
    {
        out_level = 0;
        out_ci = nullptr;
        out_cl = nullptr;

        const int stack_size = static_cast<int>(L->ci - L->base_ci);

        if (lua_isnumber(L, argPos))
        {
            out_level = lua_tointeger(L, argPos);
            out_ci = resolve_visible_stack_level(L, out_level);
            if (!out_ci)
            {
                luaL_argerror(L, argPos, "level out of range");
                return false;
            }
        }
        else if (lua_isfunction(L, argPos))
        {
            for (int i = 1; i < stack_size; ++i)
            {
                CallInfo* ci = L->ci - i;
                if (is_internal_stack_frame(ci))
                    continue;

                if (!ci->func || !ttisfunction(ci->func))
                    continue;

                Closure* active = clvalue(ci->func);
                Closure* wanted = clvalue(luaA_toobject(L, argPos));
                if (active == wanted)
                {
                    out_level = i;
                    out_ci = ci;
                    break;
                }
            }

            if (out_level == 0)
            {
                luaL_argerror(L, argPos, "function not found in call stack");
                return false;
            }
        }
        else
        {
            luaL_argerror(L, argPos, "function or number expected");
            return false;
        }

        if (!out_ci)
        {
            out_ci = resolve_visible_stack_level(L, out_level);
            if (!out_ci)
            {
                luaL_argerror(L, argPos, "invalid level");
                return false;
            }
        }

        if (!out_ci->func || !ttisfunction(out_ci->func))
        {
            luaL_argerror(L, argPos, "not a function");
            return false;
        }

        out_cl = clvalue(out_ci->func);
        if (!out_cl)
        {
            luaL_argerror(L, argPos, "not a function");
            return false;
        }

        if (out_cl->isC)
        {
            luaL_argerror(L, argPos, "luau function expected");
            return false;
        }

        if (out_ci < L->base_ci || out_ci > L->ci)
        {
            luaL_error(L, "invalid callinfo");
            return false;
        }

        if (!out_ci->base || !out_ci->top)
        {
            luaL_error(L, "callinfo base/top is null");
            return false;
        }

        return true;
    }

    int debug_getstack(lua_State* L)
    {

        int arg = 0;
        lua_State* target = L;

        if (lua_isthread(L, 1))
        {
            target = lua_tothread(L, 1);
            if (!target)
                luaL_argerror(L, 1, "invalid thread");

            arg = 1;
        }

        const int level = luaL_checkinteger(L, arg + 1);
        CallInfo* ci = resolve_visible_stack_level(target, level);
        if (!ci)
            luaL_argerror(L, arg + 1, "level out of range");

        if (ci < target->base_ci || ci > target->ci)
            luaL_error(L, "invalid callinfo");

        if (!ci->func || ci->func->tt != LUA_TFUNCTION)
            luaL_error(L, "invalid stack frame");

        Closure* closure = clvalue(ci->func);
        if (closure && closure->isC)
            luaL_error(L, "cannot get stack of a C function");

        if (!ci->base)
            luaL_error(L, "callinfo base is null");

        const int frame_size = stack_frame_size(target, ci, closure);

        if (lua_isnumber(L, arg + 2))
        {
            const int idx = lua_tointeger(L, arg + 2) - 1;

            if (idx < 0 || idx >= frame_size)
            {
                lua_pushnil(L);
                return 1;
            }

            StkId slot = ci->base + idx;
            if (slot < target->stack || slot >= target->stack + target->stacksize)
            {
                lua_pushnil(L);
                return 1;
            }

            luaC_threadbarrier(L);
            luaA_pushvalue(L, slot);
        }
        else
        {
            lua_newtable(L);

            for (int i = 0; i < frame_size; ++i)
            {
                StkId slot = ci->base + i;
                if (slot < target->stack || slot >= target->stack + target->stacksize)
                    break;

                luaC_threadbarrier(L);
                luaA_pushvalue(L, slot);
                lua_rawseti(L, -2, i + 1);
            }
        }

        return 1;
    }

    int debug_setstack(lua_State* L)
    {

        int level = 0;
        CallInfo* ci = nullptr;
        Closure* closure = nullptr;
        if (!resolve_stack_target(L, 1, level, ci, closure))
            return 0;

        const auto idx = luaL_checkinteger(L, 2) - 1;
        const int frame_size = stack_frame_size(L, ci, closure);
        if (idx >= frame_size || idx < 0)
        {
            luaL_argerror(L, 2, "index out of range");
        }

        const TValue* new_value = luaA_toobject(L, 3);
        if (!new_value)
        {
            luaL_argerror(L, 3, "invalid value");
        }

        setobj2s(L, ci->base + idx, new_value);
        return 0;
    }

    int debug_validlevel(lua_State* L)
    {
        int level = (int)luaL_checkinteger(L, 1);

        lua_Debug ar;
        bool valid = lua_getinfo(L, level, "f", &ar) != 0 && lua_isfunction(L, -1);
        if (valid)
            lua_pop(L, 1);

        lua_pushboolean(L, valid ? 1 : 0);
        return 1;
    }

    int debug_getcallstack(lua_State* L)
    {
        lua_State* target = L;
        if (lua_isthread(L, 1))
            target = lua_tothread(L, 1);

        lua_newtable(L);
        int outIdx = 1;

        lua_Debug ar;
        for (int level = (target == L ? 1 : 0); lua_getinfo(target, level, "fnls", &ar); ++level)
        {

            if (target != L)
                lua_xmove(target, L, 1);

            if (!lua_isfunction(L, -1))
            {
                lua_pop(L, 1);
                continue;
            }

            lua_newtable(L);

            lua_pushvalue(L, -2);
            lua_setfield(L, -2, "func");

            lua_pushinteger(L, ar.currentline > 0 ? ar.currentline : ar.linedefined);
            lua_setfield(L, -2, "line");

            lua_pushinteger(L, ar.currentline);
            lua_setfield(L, -2, "currentline");

            if (ar.name)
            {
                lua_pushstring(L, ar.name);
                lua_setfield(L, -2, "name");
            }

            if (ar.source)
            {
                lua_pushstring(L, ar.source);
                lua_setfield(L, -2, "source");
            }

            lua_rawseti(L, -3, outIdx++);
            lua_pop(L, 1);
        }

        return 1;
    }

    int debug_getinfo(lua_State* L)
    {

        luaL_checkany(L, 1);

        if (!(lua_isfunction(L, 1) || lua_isnumber(L, 1)))
        {
            luaL_argerror(L, 1, "function or number");
        }

        Closure* identity = nullptr;
        int level;
        if (lua_isnumber(L, 1))
        {
            level = lua_tointeger(L, 1);
        }
        else
        {
            identity = clvalue(luaA_toobject(L, 1));
            auto record = Closures::HookRecords.find(identity);
            if (record != Closures::HookRecords.end() && record->second.OriginalRef != LUA_NOREF)
            {
                lua_getref(L, record->second.OriginalRef);
                lua_replace(L, 1);
            }
            level = -lua_gettop(L);
        }

        const char* desc = "sluanf";

        lua_Debug ar;
        if (!lua_getinfo(L, level, desc, &ar))
        {
            luaL_argerror(L, 1, "invalid level");
        }

        if (!lua_isfunction(L, -1))
        {
            luaL_argerror(L, 1, "level does not point to a function.");
        }

        if (identity)
        {

            luaC_threadbarrier(L);
            setclvalue(L, L->top - 1, identity);
        }

        lua_newtable(L);
        {
            if (std::strchr(desc, 's'))
            {
                lua_pushstring(L, ar.source);
                lua_setfield(L, -2, "source");

                lua_pushstring(L, ar.short_src);
                lua_setfield(L, -2, "short_src");

                lua_pushstring(L, ar.what);
                lua_setfield(L, -2, "what");

                lua_pushinteger(L, ar.linedefined);
                lua_setfield(L, -2, "linedefined");
            }

            if (std::strchr(desc, 'l'))
            {
                lua_pushinteger(L, ar.currentline);
                lua_setfield(L, -2, "currentline");
            }

            if (std::strchr(desc, 'u'))
            {
                lua_pushinteger(L, ar.nupvals);
                lua_setfield(L, -2, "nups");
            }

            if (std::strchr(desc, 'a'))
            {
                lua_pushinteger(L, ar.isvararg);
                lua_setfield(L, -2, "is_vararg");

                lua_pushinteger(L, ar.nparams);
                lua_setfield(L, -2, "numparams");
            }

            if (std::strchr(desc, 'n'))
            {
                lua_pushstring(L, ar.name);
                lua_setfield(L, -2, "name");
            }

            if (std::strchr(desc, 'f'))
            {
                lua_pushvalue(L, -2);
                lua_remove(L, -3);
                lua_setfield(L, -2, "func");
            }
        }

        return 1;
    }

    int debug_setinfo(lua_State* L)
    {

        luaL_checkany(L, 1);
        luaL_checktype(L, 2, LUA_TTABLE);

        int level;
        if (lua_isnumber(L, 1))
        {
            level = lua_tointeger(L, 1);
        }
        else if (lua_isfunction(L, 1))
        {
            level = -lua_gettop(L);
        }
        else
        {
            luaL_argerror(L, 1, "function or number");
            return 0;
        }

        lua_Debug ar;
        if (!lua_getinfo(L, level, "f", &ar))
        {
            luaL_argerror(L, 1, "invalid level");
            return 0;
        }

        if (!lua_isfunction(L, -1))
        {
            luaL_argerror(L, 1, "level does not point to a function");
            return 0;
        }

        if (lua_iscfunction(L, -1))
        {
            luaL_argerror(L, 1, "cannot modify C functions");
            return 0;
        }

        Closure* cl = clvalue(luaA_toobject(L, -1));
        if (!cl || !cl->l.p)
        {
            luaL_argerror(L, 1, "invalid closure");
            return 0;
        }

        Proto* p = cl->l.p;
        int modified = 0;

        lua_getfield(L, 2, "source");
        if (!lua_isnil(L, -1))
        {
            size_t len = 0;
            const char* src = luaL_checklstring(L, -1, &len);
            if (src && len > 0)
                p->source = luaS_newlstr(L, src, len);
            modified = 1;
        }
        lua_pop(L, 1);

        lua_getfield(L, 2, "linedefined");
        if (lua_isnil(L, -1))
        {
            lua_pop(L, 1);
            lua_getfield(L, 2, "currentline");
        }
        if (!lua_isnil(L, -1))
        {
            p->linedefined = (int)luaL_checkinteger(L, -1);
            modified = 1;
        }
        lua_pop(L, 1);

        lua_getfield(L, 2, "name");
        if (!lua_isnil(L, -1))
        {
            size_t len = 0;
            const char* name = luaL_checklstring(L, -1, &len);
            if (name && len > 0)
                p->debugname = luaS_newlstr(L, name, len);
            modified = 1;
        }
        lua_pop(L, 1);

        lua_pushboolean(L, modified);
        return 1;
    }
}
