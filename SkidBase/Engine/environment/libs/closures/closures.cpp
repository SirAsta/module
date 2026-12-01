#include "Closures.hpp"

#include <Engine/environment/env.hpp>

namespace Closures
{
    std::unordered_set<Closure*> HiddenClosures;
    std::vector<HiddenLevel> HiddenLevels;

    void register_lib(lua_State* L)
    {
        funcnameinc = 0;

        lua_pushcclosurek(L, Closures::HookLuaDispatcher, LuaHookDispatcherName, 0, DispatchContinuation);
        lua_setglobal(L, LuaHookDispatcherName);

        Runtime->make_global(L, "loadstring", Closures::loadstring, funcnameinc++);
       Runtime->make_global(L, "hookfunction", Closures::hookfunction, funcnameinc++);
       Runtime->make_global(L, "hookfunc", Closures::hookfunction, funcnameinc++);
       Runtime->make_global(L, "replaceclosure", Closures::hookfunction, funcnameinc++);
      Runtime->make_global(L, "newcclosure", Closures::newcclosure, funcnameinc++);
        Runtime->make_global(L, "newlclosure", Closures::newlclosure, funcnameinc++);
        Runtime->make_global(L, "isnewcclosure", Closures::isnewcclosure, funcnameinc++);
      Runtime->make_global(L, "restorefunction", Closures::restorefunction, funcnameinc++);
        Runtime->make_global(L, "restorefunc", Closures::restorefunction, funcnameinc++);
        Runtime->make_global(L, "isfunctionhooked", Closures::isfunctionhooked, funcnameinc++);
        Runtime->make_global(L, "clonefunction", Closures::clonefunction, funcnameinc++);
       Runtime->make_global(L, "iscclosure", Closures::iscclosure, funcnameinc++);
       Runtime->make_global(L, "islclosure", Closures::islclosure, funcnameinc++);
       Runtime->make_global(L, "isourclosure", Closures::is_executor_closure, funcnameinc++);
       Runtime->make_global(L, "checkclosure", Closures::is_executor_closure, funcnameinc++);
       Runtime->make_global(L, "isexecutorclosure", Closures::is_executor_closure, funcnameinc++);
       Runtime->make_global(L, "isexecutorfunction", Closures::is_executor_closure, funcnameinc++);
     Runtime->make_global(L, "gettenv", Closures::gettenv, funcnameinc++);
        Runtime->make_global(L, "compareclosures", Closures::compareclosures, funcnameinc++);
        Runtime->make_global(L, "comparefunctions", Closures::compareclosures, funcnameinc++);
        Runtime->make_global(L, "comparefunction", Closures::compareclosures, funcnameinc++);
      Runtime->make_global(L, "hooksignal", Closures::hooksignal, funcnameinc++);
        Runtime->make_global(L, "restoresignal", Closures::restoresignal, funcnameinc++);
        Runtime->make_global(L, "issignalhooked", Closures::issignalhooked, funcnameinc++);
        Runtime->make_global(L, "is_signal_hooked", Closures::issignalhooked, funcnameinc++);
       Runtime->make_global(L, "setstackhidden", Closures::setstackhidden, funcnameinc++);
        Runtime->make_global(L, "sethiddenstack", Closures::setstackhidden, funcnameinc++);
        Runtime->make_global(L, "set_stack_hidden", Closures::setstackhidden, funcnameinc++);
        Runtime->make_global(L, "ishiddenstack", Closures::ishiddenstack, funcnameinc++);
        Runtime->make_global(L, "isstackhidden", Closures::ishiddenstack, funcnameinc++);
        Runtime->make_global(L, "is_stack_hidden", Closures::ishiddenstack, funcnameinc++);
        Runtime->make_global(L, "setname", Closures::setname, funcnameinc++);

        Runtime->make_global(L, "hookproto",             Closures::hookproto,             funcnameinc++);
        Runtime->make_global(L, "isprotohooked",         Closures::isprotohooked,         funcnameinc++);
        Runtime->make_global(L, "restoreproto",          Closures::restoreproto,          funcnameinc++);
        Runtime->make_global(L, "getfunctionreferences", Closures::getfunctionreferences, funcnameinc++);

        HardenedErrorFrames.clear();

        lua_setframehiddenfilter(&FrameHiddenFilter);

        EnsureInvokeSecurityHook(L);

    }
}
