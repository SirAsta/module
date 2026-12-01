#pragma once
#include <string>
#include <cstdint>
#include <cstring>

#include <lstate.h>
#include <ldo.h>
#include <lfunc.h>
#include <lgc.h>
#include <lmem.h>
#include <lstring.h>
#include <lualib.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <Support/Utils.hpp>
#include <Support/Globals.hpp>
#include <Engine/execution/execution.hpp>
#include <Engine/task_scheduler/task_scheduler.hpp>
#include <Engine/environment/env.hpp>
#include <Engine/environment/hooks/hooks.hpp>
#include <Engine/environment/libs/signals/signals.hpp>
#include <Engine/environment/yielding/yielding.hpp>
#include <Support/Log.hpp>

namespace Closures
{
#define lua_check(L, i) if (lua_gettop(L) > i) { lua_settop(L, i); }

    inline int funcnameinc = 0;

    struct HookRecord
    {
        int TargetRef = LUA_NOREF;
        int OriginalRef = LUA_NOREF;
        int HookRef = LUA_NOREF;
        Closure* OriginalClosure = nullptr;
        bool PreserveFrameIdentity = false;
        bool WasExecutorClosure = false;
    };

    struct NewCClosureRecord
    {
        int FunctionRef = LUA_NOREF;
        bool Reusable = false;
        bool TemporaryInstallation = false;
    };

    static constexpr const char* LuaHookDispatcherName = "__skid_hookfunction_dispatch";

    inline std::unordered_map<Closure*, HookRecord> HookRecords;

    inline std::unordered_set<Closure*> NamecallHookTargets;
    inline std::atomic<uint64_t> HookEpoch{ 1 };

    inline std::unordered_map<Proto*, int> HookProtoRecords;
    inline std::unordered_map<Closure*, NewCClosureRecord> NewCClosureRefs;
    inline std::unordered_set<Closure*> WrappedClosures;
    inline int LuaHookDispatcherRef = LUA_NOREF;

    struct NamecallFrame
    {
        int Depth;
        Closure* Target;
        TString* Atom;
        int AtomRef = LUA_NOREF;
        int ThreadRef = LUA_NOREF;
    };
    inline std::unordered_map<lua_State*, std::vector<NamecallFrame>> NamecallFrames;

    struct SignalRecord
    {
        int SignalRef = LUA_NOREF;
        int ConnectionsRef = LUA_NOREF;
        int FunctionsRef = LUA_NOREF;
        int HookRef = LUA_NOREF;
        int CallbackRef = LUA_NOREF;
    };
    inline std::unordered_map<void*, SignalRecord> SignalRecords;

    inline int DebugInfoOriginalRef = LUA_NOREF;

    inline int InvokeOriginalRef = LUA_NOREF;
    inline bool InvokeHookInstalled = false;

    inline void ensure_debug_info_hook(lua_State* L);
    inline void ensure_debug_traceback_hook(lua_State* L);
    inline void ensure_fenv_globals(lua_State* L);
    inline void EnsureInvokeSecurityHook(lua_State* L);
    inline bool IsExecutorClosure(Closure* closure);

    extern std::unordered_set<Closure*> HiddenClosures;
    struct HiddenLevel { lua_State* L; int level; Closure* cl; };
    extern std::vector<HiddenLevel> HiddenLevels;

    inline std::unordered_map<Closure*, int> HiddenClosureRefs;

    inline std::unordered_map<Closure*, void*> HiddenClosureOrigEnvs;
    inline std::unordered_set<Closure*> HardenedErrorFrames;

    inline void ResetLibraryState()
    {
        HookRecords.clear();
        NamecallHookTargets.clear();
        HookEpoch.fetch_add(1, std::memory_order_relaxed);
        HookProtoRecords.clear();
        NewCClosureRefs.clear();
        WrappedClosures.clear();
        LuaHookDispatcherRef = LUA_NOREF;
        NamecallFrames.clear();
        SignalRecords.clear();
        InvokeOriginalRef = LUA_NOREF;
        InvokeHookInstalled = false;
        DebugInfoOriginalRef = LUA_NOREF;
        HiddenClosures.clear();
        HiddenLevels.clear();
        HiddenClosureRefs.clear();
        HiddenClosureOrigEnvs.clear();
        HardenedErrorFrames.clear();
    }

    inline void HideClosure(lua_State* L, Closure* cl)
    {
        if (!cl) return;
        if (!HiddenClosures.insert(cl).second)
            return;

        luaC_threadbarrier(L);
        setclvalue(L, L->top, cl);
        incr_top(L);
        HiddenClosureRefs[cl] = lua_ref(L, -1);
        lua_pop(L, 1);

        if (!IsExecutorClosure(cl) && cl->env && HiddenClosureOrigEnvs.find(cl) == HiddenClosureOrigEnvs.end())
        {
            HiddenClosureOrigEnvs[cl] = cl->env;

            luaC_threadbarrier(L);
            setclvalue(L, L->top, cl);
            incr_top(L);
            lua_newtable(L);
            lua_setfenv(L, -2);
            lua_pop(L, 1);
        }
    }

    inline void HideClosure(lua_State* L, Closure* hidden, Closure*)
    {
        HideClosure(L, hidden);
    }

    inline void UnhideClosure(lua_State* L, Closure* cl)
    {
        if (!cl) return;
        if (HiddenClosures.erase(cl) == 0)
            return;

        auto ref = HiddenClosureRefs.find(cl);
        if (ref != HiddenClosureRefs.end())
        {
            if (L)
                lua_unref(L, ref->second);
            HiddenClosureRefs.erase(ref);
        }

        auto envIt = HiddenClosureOrigEnvs.find(cl);
        if (envIt != HiddenClosureOrigEnvs.end())
        {
            cl->env = static_cast<decltype(cl->env)>(envIt->second);
            if (L && cl->env)
                luaC_objbarrier(L, cl, cl->env);
            HiddenClosureOrigEnvs.erase(envIt);
        }
    }

    inline int FrameHiddenFilter(lua_State* L, int level)
    {
        if (!L || level < 0)
            return 0;

        if (unsigned(level) >= unsigned(L->ci - L->base_ci))
            return 0;

        TValue* func = (L->ci - level)->func;
        if (!ttisfunction(func))
            return 0;

        return HiddenClosures.contains(clvalue(func)) ? 1 : 0;
    }

    static inline bool cl_isC(Closure* c) {
        return c->isC;
    }

    static inline uint8_t cl_nups(Closure* c) {
        return c->nupvalues;
    }

    static inline void gc_barrier(lua_State* L, global_State* g) {
        L->marked &= ~4u;
        L->gclist = g->gray;
        g->gray = obj2gco(L);
    }

    static inline Closure* to_closure(lua_State* L, int index)
    {
        luaL_checktype(L, index, LUA_TFUNCTION);
        return clvalue(index2addr(L, index));
    }

    static inline void push_closure(lua_State* L, Closure* closure)
    {
        luaC_threadbarrier(L);
        setclvalue(L, L->top, closure);
        incr_top(L);
    }

    static inline void set_closure_debugname(lua_State* L, Closure* cl, const char* name)
    {
        if (!cl || !cl->isC || !name)
            return;

        cl->c.debugname = luaS_new(L, name);
        luaC_objbarrier(L, cl, cl->c.debugname);
    }

    static inline int finish_yieldable_call(lua_State* L)
    {
        if (L->status == SCHEDULED_REENTRY || L->status == LUA_YIELD || L->status == LUA_BREAK)
            return C_CALL_YIELD;

        return lua_gettop(L);
    }

    inline void ReleaseNamecallFrame(lua_State* L, const NamecallFrame& frame)
    {
        if (frame.AtomRef != LUA_NOREF) lua_unref(L, frame.AtomRef);
        if (frame.ThreadRef != LUA_NOREF) lua_unref(L, frame.ThreadRef);
    }

    inline bool RestoreNamecallAtom(lua_State* L)
    {
        auto found = NamecallFrames.find(L);
        if (found == NamecallFrames.end()) return false;
        auto& frames = found->second;
        const int depth = int(L->ci - L->base_ci);
        for (auto it = frames.begin(); it != frames.end();)
        {
            const bool active = it->Depth > 0 && it->Depth <= depth &&
                ttisfunction((L->base_ci + it->Depth)->func) &&
                clvalue((L->base_ci + it->Depth)->func) == it->Target;
            if (!active)
            {
                ReleaseNamecallFrame(L, *it);
                it = frames.erase(it);
            }
            else ++it;
        }
        if (frames.empty())
        {
            NamecallFrames.erase(found);
            return false;
        }
        L->namecall = frames.back().Atom;
        return true;
    }

    inline void UpdateNamecallAtom(lua_State* L, TString* atom)
    {
        L->namecall = atom;
        auto found = NamecallFrames.find(L);
        if (found == NamecallFrames.end() || found->second.empty())
            return;
        auto& frame = found->second.back();
        if (frame.AtomRef != LUA_NOREF)
        {
            lua_unref(L, frame.AtomRef);
            frame.AtomRef = LUA_NOREF;
        }
        frame.Atom = atom;
        if (atom)
        {
            lua_pushlstring(L, atom->data, atom->len);
            frame.AtomRef = lua_ref(L, -1);
            lua_pop(L, 1);
        }
    }

    inline void BeginNamecallFrame(lua_State* L, Closure* target)
    {
        auto& frames = NamecallFrames[L];
        const int depth = int(L->ci - L->base_ci);
        while (!frames.empty() && frames.back().Depth >= depth)
        {
            ReleaseNamecallFrame(L, frames.back());
            frames.pop_back();
        }
        if (frames.size() >= 128)
            luaL_error(L, "namecall hook nesting limit exceeded");
        NamecallFrame frame{ depth, target, L->namecall };
        lua_pushthread(L);
        frame.ThreadRef = lua_ref(L, -1);
        lua_pop(L, 1);
        if (frame.Atom)
        {
            lua_pushlstring(L, frame.Atom->data, frame.Atom->len);
            frame.AtomRef = lua_ref(L, -1);
            lua_pop(L, 1);
        }
        frames.push_back(frame);
    }

    inline void EndNamecallFrame(lua_State* L)
    {
        auto found = NamecallFrames.find(L);
        if (found == NamecallFrames.end()) return;
        auto& frames = found->second;
        const int depth = int(L->ci - L->base_ci);
        if (frames.empty() || frames.back().Depth != depth || frames.back().Target != curr_func(L))
            return;
        L->namecall = frames.back().Atom;
        ReleaseNamecallFrame(L, frames.back());
        frames.pop_back();
        RestoreNamecallAtom(L);
    }

    static int DispatchContinuation(lua_State* L, int status)
    {
        EndNamecallFrame(L);
        return lua_gettop(L);
    }

    static inline int call_referenced_function(lua_State* L, int ref)
    {
        lua_getref(L, ref);
        if (!lua_isfunction(L, -1))
        {
            luaL_error(L, "hookfunction: referenced value is not a function");
        }

        lua_insert(L, 1);
        luaD_callint(L, L->base, LUA_MULTRET, lua_isyieldable(L) != 0);
        int result = finish_yieldable_call(L);
        return result;
    }

    static Closure* clone_closure(lua_State* L, Closure* source)
    {
        Closure* clone = nullptr;

        if (source->isC)
        {
            clone = luaF_newCclosure(L, source->nupvalues, source->env);
            clone->stacksize = source->stacksize;
            clone->preload = source->preload;
            clone->c.f = source->c.f;
            clone->c.cont = static_cast<lua_Continuation>(source->c.cont);
            clone->c.debugname = source->c.debugname;

            for (int i = 0; i < source->nupvalues; ++i)
                setobj2n(L, &clone->c.upvals[i], &source->c.upvals[i]);

            auto wrapped = NewCClosureRefs.find(source);
            if (wrapped != NewCClosureRefs.end())
            {
                NewCClosureRefs[clone] = { wrapped->second.FunctionRef, false, wrapped->second.TemporaryInstallation };
            }
        }
        else
        {
            clone = luaF_newLclosure(L, source->nupvalues, source->env, source->l.p);
            clone->stacksize = source->stacksize;
            clone->preload = source->preload;

            for (int i = 0; i < source->nupvalues; ++i)
                setobj2n(L, &clone->l.uprefs[i], &source->l.uprefs[i]);
        }

        auto active = HookRecords.find(source);
        if (active != HookRecords.end() && active->second.HookRef != LUA_NOREF)
        {

            HookRecord snapshot = active->second;
            push_closure(L, clone);
            snapshot.TargetRef = lua_ref(L, -1);
            auto retain = [&](int reference) {
                if (reference == LUA_NOREF)
                    return LUA_NOREF;
                lua_getref(L, reference);
                const int retained = lua_ref(L, -1);
                lua_pop(L, 1);
                return retained;
            };
            snapshot.OriginalRef = retain(snapshot.OriginalRef);
            snapshot.HookRef = retain(snapshot.HookRef);
            snapshot.PreserveFrameIdentity = false;
            snapshot.WasExecutorClosure = Shared::ExecutorClosures.contains(clone);
            HookRecords[clone] = snapshot;
            lua_pop(L, 1);
        }
        return clone;
    }

    static inline void push_clone(lua_State* L, Closure* source)
    {
        push_closure(L, clone_closure(L, source));
    }

    static void copy_closure_body(lua_State* L, Closure* target, Closure* source)
    {
        target->stacksize = source->stacksize;
        target->preload = source->preload;
        target->nupvalues = source->nupvalues;
        target->env = source->env;
        if (source->env)
            luaC_objbarrier(L, target, source->env);

        if (source->isC)
        {
            target->c.f = source->c.f;
            target->c.cont = static_cast<lua_Continuation>(source->c.cont);
            target->c.debugname = source->c.debugname;
            if (target->c.debugname)
                luaC_objbarrier(L, target, target->c.debugname);

            for (int i = 0; i < source->nupvalues; ++i)
            {
                setobj2n(L, &target->c.upvals[i], &source->c.upvals[i]);
                luaC_barrier(L, target, &target->c.upvals[i]);
            }
        }
        else
        {
            target->l.p = source->l.p;
            if (source->l.p)
                luaC_objbarrier(L, target, source->l.p);

            for (int i = 0; i < source->nupvalues; ++i)
            {
                setobj2n(L, &target->l.uprefs[i], &source->l.uprefs[i]);
                luaC_barrier(L, target, &target->l.uprefs[i]);
            }
        }
    }

    static inline int call_hook_body(lua_State* L, int reference)
    {
        Closure* current = curr_func(L);
        auto record = HookRecords.find(current);
        if (record != HookRecords.end() && record->second.OriginalRef != LUA_NOREF)
        {

            for (CallInfo* caller = L->ci - 1; caller > L->base_ci; --caller)
            {
                if (ttisfunction(caller->func) && clvalue(caller->func) == current)
                    return call_referenced_function(L, record->second.OriginalRef);
            }
        }
        const bool namecall = record != HookRecords.end() && record->second.OriginalClosure &&
            record->second.OriginalClosure->isC &&
            IsInstanceNamecallFunction(record->second.OriginalClosure->c.f);
        if (namecall) BeginNamecallFrame(L, current);
        const int result = call_referenced_function(L, reference);
        if (namecall && result != C_CALL_YIELD) EndNamecallFrame(L);
        return result;
    }

    inline int NewCClosureDispatcher(lua_State* L)
    {
        Closure* current = curr_func(L);
        auto it = NewCClosureRefs.find(current);
        if (it == NewCClosureRefs.end() || it->second.FunctionRef == LUA_NOREF)
        {
            luaL_error(L, "newcclosure: missing wrapped function");
        }

        return call_hook_body(L, it->second.FunctionRef);
    }

    inline int HookCDispatcher(lua_State* L)
    {
        Closure* current = curr_func(L);
        auto it = HookRecords.find(current);
        if (it == HookRecords.end() || it->second.HookRef == LUA_NOREF)
        {
            luaL_error(L, "hookfunction: missing hook");
        }

        return call_hook_body(L, it->second.HookRef);
    }

    inline int HookLuaDispatcher(lua_State* L)
    {

        if (L->ci > L->base_ci)
        {
            TValue* callerValue = (L->ci - 1)->func;
            if (callerValue && ttisfunction(callerValue))
            {
                Closure* caller = clvalue(callerValue);
                if (caller && !caller->isC)
                {

                    auto snapshot = HookRecords.find(caller);
                    if (snapshot != HookRecords.end() && snapshot->second.HookRef != LUA_NOREF)
                    {
                        int reference = snapshot->second.HookRef;
                        for (CallInfo* frame = L->ci - 2; frame > L->base_ci; --frame)
                        {
                            if (ttisfunction(frame->func) && clvalue(frame->func) == caller)
                            {
                                reference = snapshot->second.OriginalRef;
                                break;
                            }
                        }
                        lua_remove(L, 1);
                        return call_referenced_function(L, reference);
                    }
                    auto byProto = HookProtoRecords.find(caller->l.p);
                    if (byProto != HookProtoRecords.end() && byProto->second != LUA_NOREF)
                    {
                        lua_remove(L, 1);
                        return call_referenced_function(L, byProto->second);
                    }
                }
            }
        }

        Closure* target = to_closure(L, 1);
        lua_remove(L, 1);

        auto it = HookRecords.find(target);
        if (it == HookRecords.end() || it->second.HookRef == LUA_NOREF)
        {
            luaL_error(L, "hookfunction: missing Lua hook");
        }

        return call_referenced_function(L, it->second.HookRef);
    }

    static Proto* ensure_lua_hook_dispatcher_proto(lua_State* L)
    {
        if (LuaHookDispatcherRef != LUA_NOREF)
        {
            lua_getref(L, LuaHookDispatcherRef);
            Closure* closure = clvalue(index2addr(L, -1));
            Proto* proto = closure->l.p;
            lua_pop(L, 1);
            return proto;
        }

        std::string bytecode = Execution::CompileScript("local f = debug.info(1, \"f\"); return __skid_hookfunction_dispatch(f, ...)");
        if (luau_load(L, "=hookfunction", bytecode.data(), bytecode.size(), NULL) != LUA_OK)
        {
            lua_error(L);
        }

        Closure* closure = clvalue(index2addr(L, -1));
        task_scheduler::SetProtoCapabilities(closure->l.p, &MaxCapabilities);
        LuaHookDispatcherRef = lua_ref(L, -1);
        Proto* proto = closure->l.p;
        lua_pop(L, 1);
        return proto;
    }

    static Proto* make_hook_dispatcher_proto(lua_State* L, Proto* nameSource)
    {
        std::string bytecode = Execution::CompileScript("local f = debug.info(1, \"f\"); return __skid_hookfunction_dispatch(f, ...)");
        if (luau_load(L, "=hookfunction", bytecode.data(), bytecode.size(), NULL) != LUA_OK)
        {
            lua_error(L);
        }

        Closure* loader = clvalue(index2addr(L, -1));
        Proto* proto = loader->l.p;
        task_scheduler::SetProtoCapabilities(proto, &MaxCapabilities);

        if (nameSource && nameSource->debugname)
        {
            proto->debugname = static_cast<TString*>(nameSource->debugname);
            luaC_objbarrier(L, proto, proto->debugname);
        }

        return proto;
    }

    static void set_bare_env(lua_State* L, int absIdx)
    {
        lua_newtable(L);
        lua_setfenv(L, absIdx);
    }

    inline void HardenErrorFrameLibs(lua_State* L)
    {
        static const char* const names[] = { "xpcall", "pcall", "error", "assert" };

        const int top = lua_gettop(L);

        for (const char* name : names)
        {
            lua_getglobal(L, name);

            if (lua_isfunction(L, -1))
            {
                Closure* cl = clvalue(index2addr(L, -1));
                if (cl && HardenedErrorFrames.insert(cl).second)
                    set_bare_env(L, lua_gettop(L));
            }

            lua_settop(L, top);
        }

        lua_settop(L, top);
    }

    static int ProtectedMetamethodTrampoline(lua_State* L)
    {
        int nargs = lua_gettop(L);

        lua_pushvalue(L, lua_upvalueindex(1));
        lua_insert(L, 1);

        if (lua_pcall(L, nargs, LUA_MULTRET, 0) != LUA_OK)
        {
            lua_error(L);
        }

        return lua_gettop(L);
    }

    static int PushOldTrampoline(lua_State* L, int oldIdx)
    {
        Closure* original = clvalue(index2addr(L, oldIdx));

        if (original->isC && !HookRecords.contains(original))
        {

            Closure* clone = clone_closure(L, original);
            push_closure(L, clone);
            set_bare_env(L, lua_gettop(L));
            return 1;
        }

        lua_pushvalue(L, oldIdx);
        lua_pushcclosurek(L, ProtectedMetamethodTrampoline, "hookmetamethod", 1, DispatchContinuation);

        int trampIdx = lua_gettop(L);
        set_bare_env(L, trampIdx);

        Closure* tramp = clvalue(index2addr(L, trampIdx));
        HideClosure(L, tramp);
        Shared::ExecutorClosures.insert(tramp);
        if (Runtime)
            Runtime->function_array.push_back(tramp);

        return 1;
    }

    static int clonefunction(lua_State* L)
    {
        Closure* source = to_closure(L, 1);
        push_clone(L, source);
        return 1;
    }

    static int hookfunction(lua_State* L, int targetIndex, int hookIndex)
    {
        ensure_debug_info_hook(L);

        Closure* target = to_closure(L, targetIndex);
        Closure* hook = to_closure(L, hookIndex);

        const bool firstInstallation = !HookRecords.contains(target);
        const bool wasExecutorClosure = Shared::ExecutorClosures.contains(target);
        const bool nativeMethodCandidate = firstInstallation && target->isC &&
            !IsExecutorClosure(target) && !IsInstanceNamecallFunction(target->c.f);
        HookRecord& record = HookRecords[target];
        if (firstInstallation)
        {
            record.WasExecutorClosure = wasExecutorClosure;
            if (nativeMethodCandidate)
                NamecallHookTargets.insert(target);
        }
        HookEpoch.fetch_add(1, std::memory_order_relaxed);
        if (record.TargetRef == LUA_NOREF)
        {
            push_closure(L, target);
            record.TargetRef = lua_ref(L, -1);
            lua_pop(L, 1);
        }
        int previousRef = LUA_NOREF;
        if (record.OriginalRef == LUA_NOREF)
        {
            auto wrappedTarget = NewCClosureRefs.find(target);
            if (target->isC && wrappedTarget != NewCClosureRefs.end() && wrappedTarget->second.FunctionRef != LUA_NOREF)
            {
                lua_getref(L, wrappedTarget->second.FunctionRef);
            }
            else
            {
                push_clone(L, target);
            }

            record.OriginalRef = lua_ref(L, -1);
            record.OriginalClosure = to_closure(L, -1);
            lua_pop(L, 1);
        }
        else
        {
            lua_getref(L, record.OriginalRef);
            Closure* original = to_closure(L, -1);

            if (hook == original)
            {
                if (target->isC != original->isC)
                {
                    auto targetWrapped = NewCClosureRefs.find(target);
                    if (target->isC && !original->isC && targetWrapped != NewCClosureRefs.end())
                    {
                        target->stacksize = LUA_MINSTACK;
                        target->preload = 0;
                        target->nupvalues = 0;
                        target->env = original->env;
                        target->c.f = NewCClosureDispatcher;
                        target->c.cont = DispatchContinuation;
                        set_closure_debugname(L, target, "newcclosure");
                        if (original->env)
                            luaC_objbarrier(L, target, original->env);
                    }
                    else
                    {
                        lua_pop(L, 1);
                        luaL_error(L, "hookfunction: incompatible closure layout");
                    }
                }
                else
                {
                    copy_closure_body(L, target, original);

                    if (target->isC)
                    {
                        auto originalWrapped = NewCClosureRefs.find(original);
                        auto targetWrapped = NewCClosureRefs.find(target);

                        if (originalWrapped != NewCClosureRefs.end())
                        {
                            NewCClosureRefs[target] = { originalWrapped->second.FunctionRef, true };
                            WrappedClosures.insert(target);
                        }
                        else if (targetWrapped != NewCClosureRefs.end() &&
                            (targetWrapped->second.Reusable || targetWrapped->second.TemporaryInstallation))
                        {
                            NewCClosureRefs.erase(targetWrapped);
                            WrappedClosures.erase(target);
                        }
                    }
                }

                if (record.HookRef != LUA_NOREF)
                    lua_unref(L, record.HookRef);

                lua_unref(L, record.OriginalRef);
                lua_unref(L, record.TargetRef);
                if (!record.WasExecutorClosure)
                    Shared::ExecutorClosures.erase(target);
                if (!target->isC && target->l.p)
                    HookProtoRecords.erase(target->l.p);
                NamecallHookTargets.erase(target);
                HookRecords.erase(target);

                return 1;
            }

            lua_pop(L, 1);

            push_clone(L, target);
            previousRef = lua_ref(L, -1);
            lua_pop(L, 1);
            if (record.HookRef != LUA_NOREF)
            {
                lua_unref(L, record.HookRef);
                record.HookRef = LUA_NOREF;
            }
        }

        lua_pushvalue(L, hookIndex);
        record.HookRef = lua_ref(L, -1);
        lua_pop(L, 1);

        if (target->isC)
        {

            auto installed = NewCClosureRefs.find(target);
            if (installed != NewCClosureRefs.end() && installed->second.TemporaryInstallation)
            {
                NewCClosureRefs.erase(installed);
                WrappedClosures.erase(target);
            }
            auto wrappedHook = NewCClosureRefs.find(hook);
            const bool nativeTarget = record.OriginalClosure && record.OriginalClosure->isC &&
                !NewCClosureRefs.contains(record.OriginalClosure);
            const bool directC = nativeTarget && hook->isC && !HookRecords.contains(hook);
            if (directC && wrappedHook != NewCClosureRefs.end() && hook->c.f == NewCClosureDispatcher)
            {
                target->stacksize = hook->stacksize;
                target->preload = hook->preload;
                target->nupvalues = 0;
                target->env = record.OriginalClosure->env;
                target->c.f = NewCClosureDispatcher;
                target->c.cont = static_cast<lua_Continuation>(hook->c.cont);
                target->c.debugname = record.OriginalClosure->c.debugname;
                if (target->env) luaC_objbarrier(L, target, target->env);
                if (target->c.debugname) luaC_objbarrier(L, target, target->c.debugname);
                NewCClosureRefs[target] = { wrappedHook->second.FunctionRef, false, true };
                WrappedClosures.insert(target);
            }
            else if (directC && hook->nupvalues <= record.OriginalClosure->nupvalues)
            {
                copy_closure_body(L, target, hook);
                target->env = record.OriginalClosure->env;
                target->c.debugname = record.OriginalClosure->c.debugname;
                if (target->env) luaC_objbarrier(L, target, target->env);
                if (target->c.debugname) luaC_objbarrier(L, target, target->c.debugname);
            }
            else
            {
                target->c.f = HookCDispatcher;
                target->c.cont = DispatchContinuation;
            }
        }
        else
        {

            lua_getref(L, record.OriginalRef);
            Closure* original = to_closure(L, -1);
            Proto* nameSource = original->isC ? nullptr : original->l.p;
            lua_pop(L, 1);

            Proto* dispatcher = make_hook_dispatcher_proto(L, nameSource);
            HookProtoRecords[dispatcher] = record.HookRef;

            target->stacksize = dispatcher->maxstacksize;
            target->preload = 0;
            target->nupvalues = 0;
            target->env = L->gt;
            target->l.p = dispatcher;
            luaC_objbarrier(L, target, L->gt);
            luaC_objbarrier(L, target, dispatcher);

            lua_pop(L, 1);

        }

        Shared::ExecutorClosures.insert(target);
        lua_getref(L, previousRef != LUA_NOREF ? previousRef : record.OriginalRef);
        if (previousRef != LUA_NOREF)
            lua_unref(L, previousRef);
        return 1;
    }

    static int hookfunction(lua_State* L)
    {

        return hookfunction(L, 1, 2);
    }
    static int restorefunction(lua_State* L)
    {

        Closure* target = to_closure(L, 1);
        auto it = HookRecords.find(target);
        if (it == HookRecords.end() || it->second.OriginalRef == LUA_NOREF)
        {
            luaL_error(L, "restorefunction: function was never hooked");
        }

        lua_getref(L, it->second.OriginalRef);
        Closure* original = to_closure(L, -1);

        if (target->isC != original->isC)
        {
            auto targetWrapped = NewCClosureRefs.find(target);
            if (target->isC && !original->isC && targetWrapped != NewCClosureRefs.end())
            {
                target->stacksize = LUA_MINSTACK;
                target->preload = 0;
                target->nupvalues = 0;
                target->env = original->env;
                target->c.f = NewCClosureDispatcher;
                target->c.cont = DispatchContinuation;
                set_closure_debugname(L, target, "newcclosure");
                if (original->env)
                    luaC_objbarrier(L, target, original->env);

                lua_pop(L, 1);

                if (it->second.HookRef != LUA_NOREF)
                    lua_unref(L, it->second.HookRef);

                lua_unref(L, it->second.OriginalRef);
                lua_unref(L, it->second.TargetRef);
                if (!it->second.WasExecutorClosure)
                    Shared::ExecutorClosures.erase(target);
                NamecallHookTargets.erase(target);
                HookRecords.erase(it);
        HookEpoch.fetch_add(1, std::memory_order_relaxed);

                lua_pushboolean(L, true);
                return 1;
            }

            lua_pop(L, 1);
            luaL_error(L, "restorefunction: incompatible closure layout");
        }

        Proto* hookedProto = (!target->isC && target->l.p) ? target->l.p : nullptr;
        copy_closure_body(L, target, original);
        if (hookedProto)
            HookProtoRecords.erase(hookedProto);
        if (target->isC)
        {
            auto originalWrapped = NewCClosureRefs.find(original);
            auto targetWrapped = NewCClosureRefs.find(target);

            if (originalWrapped != NewCClosureRefs.end())
            {
                NewCClosureRefs[target] = { originalWrapped->second.FunctionRef, true };
                WrappedClosures.insert(target);
            }
            else if (targetWrapped != NewCClosureRefs.end() &&
                (targetWrapped->second.Reusable || targetWrapped->second.TemporaryInstallation))
            {
                NewCClosureRefs.erase(targetWrapped);
                WrappedClosures.erase(target);
            }
        }
        lua_pop(L, 1);

        if (it->second.HookRef != LUA_NOREF)
            lua_unref(L, it->second.HookRef);

        lua_unref(L, it->second.OriginalRef);
        lua_unref(L, it->second.TargetRef);
        if (!it->second.WasExecutorClosure)
            Shared::ExecutorClosures.erase(target);
        NamecallHookTargets.erase(target);
        HookRecords.erase(it);
        HookEpoch.fetch_add(1, std::memory_order_relaxed);

        lua_pushboolean(L, true);
        return 1;
    }

    inline int newcclosure(lua_State* L)
    {

        luaL_checktype(L, 1, LUA_TFUNCTION);

        Closure* closure = clvalue(index2addr(L, 1));

        if (closure->isC) {

            lua_pushvalue(L, 1);
            return 1;
        }

        for (auto& pair : NewCClosureRefs) {
            if (!pair.second.Reusable)
                continue;

            lua_getref(L, pair.second.FunctionRef);
            bool same = lua_isfunction(L, -1) && clvalue(index2addr(L, -1)) == closure;
            lua_pop(L, 1);

            if (same) {

                push_closure(L, pair.first);
                return 1;
            }
        }

        const char* debugname = lua_isstring(L, 2) ? lua_tostring(L, 2) : "newcclosure";

        lua_pushvalue(L, 1);

        lua_pushcclosurek(L, NewCClosureDispatcher, debugname, 1, DispatchContinuation);

        Closure* wrapper = clvalue(index2addr(L, -1));

        lua_pushvalue(L, 1);

        NewCClosureRefs[wrapper] = { lua_ref(L, -1), true };

        lua_pop(L, 1);

        WrappedClosures.insert(wrapper);

        wrapper->env = closure->env;

        Shared::ExecutorClosures.insert(wrapper);
        Runtime->function_array.push_back(wrapper);
        return 1;
    }

    inline int isnewcclosure(lua_State* L)
    {

        luaL_checktype(L, 1, LUA_TFUNCTION);
        Closure* closure = clvalue(index2addr(L, 1));
        lua_pushboolean(L, WrappedClosures.count(closure) > 0);
        return 1;
    }
    static int isfunctionhooked(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TFUNCTION);
        Closure* closure = clvalue(index2addr(L, 1));
        lua_pushboolean(L, HookRecords.count(closure) > 0 && HookRecords[closure].OriginalRef != LUA_NOREF);
        return 1;
    }

    inline int FinishLoadstring(lua_State* L, const std::string& Bytecode, const char* ChunkName)
    {
        lua_setsafeenv(L, LUA_GLOBALSINDEX, false);
        if (luau_load(L, ChunkName, Bytecode.data(), Bytecode.size(), 0) != LUA_OK)
        {
            LOGF("Loadstring", "Load failed: %s", lua_tostring(L, -1));
            lua_pushnil(L);
            lua_insert(L, -2);
            return 2;
        }

        Closure* cls = clvalue(luaA_toobject(L, -1));
        task_scheduler::SetProtoCapabilities(cls->l.p, &MaxCapabilities);

        LOGF("Loadstring", "Loaded %zu byte bytecode", Bytecode.size());
        return 1;
    }

    inline int loadstring(lua_State* L)
    {
        size_t sourceLen = 0;
        const char* rawSource = luaL_checklstring(L, 1, &sourceLen);
        std::string Source(rawSource, sourceLen);
        std::string ChunkName = luaL_optstring(L, 2, "@Script");

        LOGF("Loadstring", "Compiling %zu bytes", sourceLen);

        std::string Bytecode = Execution::CompileScript(std::move(Source));
        return FinishLoadstring(L, Bytecode, ChunkName.c_str());
    }

    static inline int frame_is_hidden_ci(CallInfo* ci)
    {
        if (!ci || !ttisfunction(ci->func))
            return 0;
        return HiddenClosures.contains(clvalue(ci->func)) ? 1 : 0;
    }

    static inline int remap_debug_info_level(lua_State* L, lua_State* L1, int level)
    {
        if (level < 0)
            return -1;

        if (level == 0)
            return 0;

        const int maxLevel = int(L1->ci - L1->base_ci);
        if (maxLevel <= 0)
            return -1;

        if (L1 == L)
        {

            for (int j = 1; j < maxLevel; ++j)
            {
                if (j > 1 && frame_is_hidden_ci(L->ci - j))
                    continue;
                if (--level == 0)
                    return j + 1;
            }
            return -1;
        }

        for (int n = 0; n < maxLevel; ++n)
        {
            if (n > 0 && frame_is_hidden_ci(L1->ci - n))
                continue;
            if (level-- == 0)
                return n;
        }
        return -1;
    }

    static int debug_info_wrapper(lua_State* L)
    {
        const int top = lua_gettop(L);
        Closure* frameIdentity = nullptr;

        int fnIdx = 0;
        if (lua_isfunction(L, 1))
            fnIdx = 1;
        else if (lua_isthread(L, 1) && lua_isfunction(L, 2))
            fnIdx = 2;

        const char* level0What = nullptr;
        bool fixLevel0Name = false;
        if (fnIdx != 0)
        {
            Closure* fn = clvalue(index2addr(L, fnIdx));

            if (HiddenClosures.contains(fn))
                return 0;

            auto it = HookRecords.find(fn);
            if (it != HookRecords.end() && it->second.OriginalRef != LUA_NOREF)
            {
                frameIdentity = fn;
                lua_getref(L, it->second.OriginalRef);
                lua_replace(L, fnIdx);
            }
        }
        else
        {
            const int levelIdx = lua_isthread(L, 1) ? 2 : 1;
            if (lua_isnumber(L, levelIdx))
            {
                lua_State* L1 = lua_isthread(L, 1) ? lua_tothread(L, 1) : L;
                const int requested = (int)lua_tointeger(L, levelIdx);
                const int mapped = remap_debug_info_level(L, L1, requested);

                if (mapped < 0)
                {

                    if (requested >= 0)
                        return 0;
                }
                else
                {
                    if (requested == 0 && L1 == L && ttisfunction(L->ci->func))
                    {
                        frameIdentity = clvalue(L->ci->func);
                        fixLevel0Name = true;
                        if (lua_type(L, levelIdx + 1) == LUA_TSTRING)
                            level0What = lua_tostring(L, levelIdx + 1);
                    }

                    const int physicalLevel = mapped - (L1 == L ? 1 : 0);
                    if (physicalLevel >= 0 && physicalLevel < L1->ci - L1->base_ci)
                    {
                        CallInfo* frame = L1->ci - physicalLevel;
                        if (ttisfunction(frame->func))
                        {
                            Closure* body = clvalue(frame->func);

                            for (CallInfo* caller = frame - 1; caller > L1->base_ci; --caller)
                            {
                                if (!ttisfunction(caller->func))
                                    continue;
                                Closure* target = clvalue(caller->func);
                                auto record = HookRecords.find(target);
                                if (record != HookRecords.end() && record->second.PreserveFrameIdentity &&
                                    record->second.OriginalClosure == body)
                                {
                                    frameIdentity = target;
                                    break;
                                }
                            }
                        }
                    }

                    lua_pushinteger(L, mapped);
                    lua_replace(L, levelIdx);
                }
            }
        }

        const int nargs = top;
        lua_rawgetfield(L, LUA_REGISTRYINDEX, "__skid_orig_dbg_info");
        lua_insert(L, 1);
        lua_call(L, nargs, LUA_MULTRET);
        const int results = lua_gettop(L);
        if (frameIdentity)
        {
            for (int i = 1; i <= results; ++i)
            {
                if (lua_isfunction(L, i))
                {
                    push_closure(L, frameIdentity);
                    lua_replace(L, i);
                }
            }
        }
        if (fixLevel0Name && level0What)
        {
            int resIdx = 1;
            for (int i = 0; level0What[i] && resIdx <= results; ++i)
            {
                if (level0What[i] == 'a')
                    resIdx += 2;
                else if (level0What[i] == 'n')
                {
                    if (lua_isnil(L, resIdx))
                    {
                        lua_pushstring(L, "info");
                        lua_replace(L, resIdx);
                    }
                    resIdx += 1;
                }
                else
                    resIdx += 1;
            }
        }
        return results;
    }

    static int debug_traceback_wrapper(lua_State* L)
    {
        const int top = lua_gettop(L);

        const int threadArg = lua_isthread(L, 1) ? 1 : 0;
        lua_State* L1 = threadArg ? lua_tothread(L, 1) : L;
        const int levelIdx = threadArg + 2;
        const bool sameThread = (L1 == L);

        int requested = sameThread ? 1 : 0;
        bool shiftIt = false;

        if (levelIdx <= top && !lua_isnoneornil(L, levelIdx))
        {
            if (lua_isnumber(L, levelIdx))
            {
                requested = (int)lua_tointeger(L, levelIdx);
                shiftIt = requested >= 0;

            }

        }
        else
        {

            shiftIt = true;
        }

        if (shiftIt)
        {

            while (lua_gettop(L) < levelIdx)
                lua_pushnil(L);

            lua_pushinteger(L, requested + (sameThread ? 1 : 0));
            lua_replace(L, levelIdx);
        }

        const int walkStart = requested;

        const int nargs = lua_gettop(L);
        lua_rawgetfield(L, LUA_REGISTRYINDEX, "__skid_orig_dbg_traceback");
        lua_insert(L, 1);
        lua_call(L, nargs, LUA_MULTRET);

        const int results = lua_gettop(L);
        if (results < 1 || lua_type(L, 1) != LUA_TSTRING)
            return results;

        std::vector<std::string> prefixes;
        std::vector<bool> hidden;
        {
            lua_Debug ar;
            for (int i = walkStart; lua_getinfo(L1, i, "fsl", &ar); ++i)
            {
                bool isHidden = false;
                if (lua_isfunction(L1, -1))
                {
                    Closure* cl = clvalue(index2addr(L1, -1));
                    isHidden = cl && HiddenClosures.contains(cl);
                }
                lua_pop(L1, 1);

                if (ar.what && strcmp(ar.what, "C") == 0)
                    continue;

                std::string line;
                if (ar.source)
                    line += ar.short_src;
                if (ar.currentline > 0)
                {
                    line += ':';
                    line += std::to_string(ar.currentline);
                }

                prefixes.push_back(line);
                hidden.push_back(isHidden);
            }
        }

        bool anyHidden = false;
        for (bool h : hidden)
            anyHidden = anyHidden || h;
        if (!anyHidden || prefixes.empty())
            return results;

        size_t len = 0;
        const char* raw = lua_tolstring(L, 1, &len);
        const std::string original(raw, len);

        if (original.empty() || original.back() != '\n')
            return results;

        std::vector<std::string> lines;
        {
            size_t start = 0;
            while (true)
            {
                size_t nl = original.find('\n', start);
                if (nl == std::string::npos)
                {
                    lines.push_back(original.substr(start));
                    break;
                }
                lines.push_back(original.substr(start, nl - start));
                start = nl + 1;
            }
        }
        if (!lines.empty() && lines.back().empty())
            lines.pop_back();

        const size_t frameCount = prefixes.size();
        if (lines.size() < frameCount)
            return results;

        static const char FunctionTag[] = " function ";
        const size_t firstFrameLine = lines.size() - frameCount;
        for (size_t k = 0; k < frameCount; ++k)
        {
            const std::string& actual = lines[firstFrameLine + k];
            const std::string& prefix = prefixes[k];

            if (actual == prefix)
                continue;

            if (actual.size() > prefix.size() &&
                actual.compare(0, prefix.size(), prefix) == 0 &&
                actual.compare(prefix.size(), sizeof(FunctionTag) - 1, FunctionTag) == 0)
                continue;

            return results;
        }

        for (size_t k = frameCount; k-- > 0;)
        {
            if (hidden[k])
                lines.erase(lines.begin() + (firstFrameLine + k));
        }

        std::string rebuilt;
        for (const std::string& line : lines)
        {
            rebuilt += line;
            rebuilt += '\n';
        }

        lua_pushlstring(L, rebuilt.data(), rebuilt.size());
        lua_replace(L, 1);
        return lua_gettop(L);
    }

    inline void ensure_debug_info_hook(lua_State* L)
    {
        int top = lua_gettop(L);

        lua_getglobal(L, "debug");
        if (!lua_istable(L, -1))
        {
            lua_settop(L, top);
            return;
        }
        int dbgIdx = top + 1;

        lua_getfield(L, dbgIdx, "info");
        if (!lua_isfunction(L, -1))
        {
            lua_settop(L, top);
            return;
        }

        Closure* info = clvalue(index2addr(L, -1));
        if (info->isC && info->c.f == debug_info_wrapper)
        {

            lua_settop(L, top);
            return;
        }

        const int dbgReadonly = lua_getreadonly(L, dbgIdx);
        lua_pushvalue(L, -1);
        DebugInfoOriginalRef = lua_ref(L, -1);
        lua_pop(L, 2);

        if (DebugInfoOriginalRef == LUA_NOREF)
        {
            lua_settop(L, top);
            return;
        }

        lua_getref(L, DebugInfoOriginalRef);
        lua_rawsetfield(L, LUA_REGISTRYINDEX, "__skid_orig_dbg_info");
        lua_setreadonly(L, dbgIdx, false);
        lua_pushcclosurek(L, debug_info_wrapper, "info", 0, DispatchContinuation);
        lua_setfield(L, dbgIdx, "info");
        lua_setreadonly(L, dbgIdx, dbgReadonly);
        lua_settop(L, top);
    }

    inline void ensure_debug_traceback_hook(lua_State* L)
    {
        const int top = lua_gettop(L);

        lua_getglobal(L, "debug");
        if (!lua_istable(L, -1))
        {
            lua_settop(L, top);
            return;
        }
        const int dbgIdx = top + 1;

        lua_getfield(L, dbgIdx, "traceback");
        if (!lua_isfunction(L, -1))
        {
            lua_settop(L, top);
            return;
        }

        Closure* tb = clvalue(index2addr(L, -1));
        if (tb->isC && tb->c.f == debug_traceback_wrapper)
        {

            lua_settop(L, top);
            return;
        }

        const int dbgReadonly = lua_getreadonly(L, dbgIdx);

        lua_rawsetfield(L, LUA_REGISTRYINDEX, "__skid_orig_dbg_traceback");
        lua_setreadonly(L, dbgIdx, false);
        lua_pushcclosurek(L, debug_traceback_wrapper, "traceback", 0, DispatchContinuation);
        lua_setfield(L, dbgIdx, "traceback");
        lua_setreadonly(L, dbgIdx, dbgReadonly);
        lua_settop(L, top);
    }

    static void resolve_fenv_target(lua_State* L, bool opt)
    {
        if (lua_isfunction(L, 1))
        {
            lua_pushvalue(L, 1);
            return;
        }

        lua_Debug ar;
        const int level = opt ? luaL_optinteger(L, 1, 1) : luaL_checkinteger(L, 1);
        luaL_argcheck(L, level >= 0, 1, "level must be non-negative");

        if (lua_getinfo(L, level, "f", &ar) == 0)
            luaL_argerror(L, 1, "invalid level");

        if (lua_isnil(L, -1))
            luaL_error(L, "no function environment for tail call at level %d", level);
    }

    inline int getfenv(lua_State* L)
    {
        const bool directArg = lua_isfunction(L, 1);
        const int level = directArg ? -1 : luaL_optinteger(L, 1, 1);
        resolve_fenv_target(L, true);

        if (level == 0)
            lua_pushvalue(L, LUA_GLOBALSINDEX);
        else
            lua_getfenv(L, -1);

        lua_setsafeenv(L, -1, false);
        return 1;
    }

    inline int setfenv(lua_State* L)
    {
        luaL_checktype(L, 2, LUA_TTABLE);
        resolve_fenv_target(L, false);

        lua_pushvalue(L, 2);
        lua_setsafeenv(L, -1, false);

        if (lua_isnumber(L, 1) && lua_tonumber(L, 1) == 0)
        {

            lua_pushthread(L);
            lua_insert(L, -2);
            lua_setfenv(L, -2);
            return 0;
        }

        if (lua_iscfunction(L, -2) || lua_setfenv(L, -2) == 0)
            luaL_error(L, "'setfenv' cannot change environment of given object");

        return 1;
    }

    inline void ensure_fenv_globals(lua_State* L)
    {
        const int top = lua_gettop(L);

        lua_getglobal(L, "setfenv");
        const bool oursSet = lua_isfunction(L, -1) && lua_iscfunction(L, -1) &&
            clvalue(index2addr(L, -1))->c.f == setfenv;
        lua_pop(L, 1);

        if (!oursSet)
            Runtime->make_global(L, "setfenv", setfenv, funcnameinc++);

        lua_settop(L, top);
    }

    inline lua_CFunction OriginalInvokeFn = nullptr;

    inline int InvokeSecurityFilter(lua_State* L)
    {
        int n = lua_gettop(L);
        for (int i = 1; i <= 2 && i <= n; ++i)
        {
            if (lua_type(L, i) == LUA_TSTRING)
            {
                const char* key = lua_tostring(L, i);
                if (key && strcmp(key, "META_SECURITY") == 0)
                {
                    lua_pushboolean(L, false);
                    return 1;
                }
            }
        }

        if (!OriginalInvokeFn)
            luaL_error(L, "Invoke: original function missing");

        return OriginalInvokeFn(L);
    }

    inline void EnsureInvokeSecurityHook(lua_State* L)
    {
        int top = lua_gettop(L);

        lua_getglobal(L, "Instance");
        if (lua_istable(L, -1))
        {
            lua_getfield(L, -1, "new");
            if (lua_isfunction(L, -1))
            {
                lua_pushliteral(L, "BindableFunction");
                if (lua_pcall(L, 1, 1, 0) == LUA_OK)
                {
                    const int inst = lua_gettop(L);

                    lua_getfield(L, inst, "Invoke");
                    if (lua_isfunction(L, -1))
                    {
                        Closure* invoke = clvalue(index2addr(L, -1));
                        if (invoke->isC && invoke->c.f != InvokeSecurityFilter)
                        {
                            if (!OriginalInvokeFn)
                                OriginalInvokeFn = invoke->c.f;
                            invoke->c.f = InvokeSecurityFilter;
                            InvokeHookInstalled = true;
                        }
                    }
                    lua_pop(L, 1);

                    lua_getfield(L, inst, "Destroy");
                    if (lua_isfunction(L, -1))
                    {
                        lua_pushvalue(L, inst);
                        if (lua_pcall(L, 1, 0, 0) != LUA_OK)
                            lua_pop(L, 1);
                    }
                    else
                    {
                        lua_pop(L, 1);
                    }
                }
            }
        }

        lua_settop(L, top);
    }

    inline void* SignalKey(lua_State* L, int index)
    {
        void* payload = lua_touserdata(L, index);
        if (!payload)
            return nullptr;

        uintptr_t inner = 0;
        __try
        {
            inner = *reinterpret_cast<uintptr_t*>(reinterpret_cast<uintptr_t>(payload) + 16);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            inner = 0;
        }

        if (inner)
            return reinterpret_cast<void*>(inner);
        return payload;
    }

    inline int SignalCallOriginal(lua_State* L)
    {
        int nargs = lua_gettop(L);

        if (nargs == 0)
        {
            lua_pushvalue(L, lua_upvalueindex(2));
            const int tableIdx = lua_gettop(L);
            const int n = (int)lua_objlen(L, tableIdx);
            for (int i = 1; i <= n; ++i)
                lua_rawgeti(L, tableIdx, i);
            lua_remove(L, tableIdx);
            nargs = n;
        }

        lua_pushvalue(L, lua_upvalueindex(1));
        void* key = lua_touserdata(L, -1);
        lua_pop(L, 1);

        auto it = key ? SignalRecords.find(key) : SignalRecords.end();
        if (it == SignalRecords.end() || it->second.FunctionsRef == LUA_NOREF)
        {
            lua_settop(L, 0);
            return 0;
        }

        lua_getref(L, it->second.FunctionsRef);
        const int funcsIdx = lua_gettop(L);
        const int count = (int)lua_objlen(L, funcsIdx);

        char firstError[1024] = {};
        for (int i = 1; i <= count; ++i)
        {
            lua_rawgeti(L, funcsIdx, i);
            if (!lua_isfunction(L, -1))
            {
                lua_pop(L, 1);
                continue;
            }
            for (int a = 1; a <= nargs; ++a)
                lua_pushvalue(L, a);
            if (lua_pcall(L, nargs, 0, 0) != LUA_OK)
            {
                const char* err = lua_tostring(L, -1);
                if (!firstError[0])
                    strncpy_s(firstError, err ? err : "original handler error", _TRUNCATE);
                lua_pop(L, 1);
            }
        }

        lua_settop(L, 0);

        if (firstError[0])
            luaL_error(L, "hooksignal: %s", firstError);

        return 0;
    }

    inline int SignalDispatcher(lua_State* L)
    {
        const int nargs = lua_gettop(L);
        lua_rawcheckstack(L, nargs + 24);

        lua_pushvalue(L, lua_upvalueindex(1));
        void* key = lua_touserdata(L, -1);
        lua_pop(L, 1);

        auto it = key ? SignalRecords.find(key) : SignalRecords.end();
        if (it == SignalRecords.end() || it->second.CallbackRef == LUA_NOREF || it->second.FunctionsRef == LUA_NOREF)
        {
            lua_settop(L, 0);
            return 0;
        }

        lua_createtable(L, nargs, 0);
        const int argsIdx = lua_gettop(L);
        for (int i = 1; i <= nargs; ++i)
        {
            lua_pushvalue(L, i);
            lua_rawseti(L, argsIdx, i);
        }

        lua_getref(L, it->second.FunctionsRef);
        const int funcsIdx = lua_gettop(L);
        const int count = (int)lua_objlen(L, funcsIdx);

        for (int i = 1; i <= count; ++i)
        {
            lua_rawgeti(L, funcsIdx, i);
            if (!lua_isfunction(L, -1))
            {
                lua_pop(L, 1);
                continue;
            }
            const int fnIdx = lua_gettop(L);

            lua_createtable(L, 0, 2);
            const int infoIdx = lua_gettop(L);
            lua_pushvalue(L, fnIdx);
            lua_setfield(L, infoIdx, "Function");
            lua_pushnumber(L, (double)(i - 1));
            lua_setfield(L, infoIdx, "Index");

            lua_getref(L, it->second.CallbackRef);
            if (!lua_isfunction(L, -1))
            {
                lua_pop(L, 1);
                lua_settop(L, funcsIdx);
                continue;
            }
            lua_pushvalue(L, infoIdx);
            for (int a = 1; a <= nargs; ++a)
                lua_rawgeti(L, argsIdx, a);

            bool allow = true;
            if (lua_pcall(L, 1 + nargs, LUA_MULTRET, 0) != LUA_OK)
            {
                lua_pop(L, 1);
            }
            else
            {
                allow = lua_gettop(L) > infoIdx && lua_toboolean(L, -1) != 0;
                lua_settop(L, infoIdx);
            }

            if (allow)
            {
                lua_pushvalue(L, fnIdx);
                for (int a = 1; a <= nargs; ++a)
                    lua_rawgeti(L, argsIdx, a);
                if (lua_pcall(L, nargs, 0, 0) != LUA_OK)
                    lua_pop(L, 1);
            }

            lua_settop(L, funcsIdx);
        }

        lua_settop(L, 0);
        return 0;
    }

    inline int issignalhooked(lua_State* L)
    {
        luaL_checkany(L, 1);

        void* key = SignalKey(L, 1);
        lua_pushboolean(L, (key && SignalRecords.find(key) != SignalRecords.end()) ? 1 : 0);
        return 1;
    }

    inline int restoresignal(lua_State* L)
    {

        luaL_checkany(L, 1);

        void* key = SignalKey(L, 1);
        auto it = key ? SignalRecords.find(key) : SignalRecords.end();
        if (it == SignalRecords.end())
        {
            lua_pushboolean(L, false);
            return 1;
        }

        SignalRecord rec = it->second;
        SignalRecords.erase(it);

        int top = lua_gettop(L);

        if (rec.FunctionsRef != LUA_NOREF)
        {
            lua_getref(L, rec.FunctionsRef);
            int funcsIdx = lua_gettop(L);
            int n = (int)lua_objlen(L, funcsIdx);
            for (int i = 1; i <= n; ++i)
            {
                lua_rawgeti(L, funcsIdx, i);
                if (lua_isfunction(L, -1))
                {
                    lua_getfield(L, 1, "Connect");
                    if (lua_isfunction(L, -1))
                    {
                        lua_pushvalue(L, 1);
                        lua_pushvalue(L, funcsIdx+1);
                        if (lua_pcall(L, 2, 0, 0) != LUA_OK)
                            lua_pop(L, 1);
                    }
                    else
                    {
                        lua_pop(L, 1);
                    }
                }
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }

        if (rec.HookRef != LUA_NOREF)
        {
            lua_getref(L, rec.HookRef);
            lua_getfield(L, -1, "Disconnect");
            if (lua_isfunction(L, -1))
            {
                lua_pushvalue(L, -2);
                if (lua_pcall(L, 1, 0, 0) != LUA_OK)
                    lua_pop(L, 1);
            }
            else
            {
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }

        if (rec.ConnectionsRef != LUA_NOREF) lua_unref(L, rec.ConnectionsRef);
        if (rec.FunctionsRef != LUA_NOREF) lua_unref(L, rec.FunctionsRef);
        if (rec.CallbackRef != LUA_NOREF) lua_unref(L, rec.CallbackRef);
        if (rec.HookRef != LUA_NOREF) lua_unref(L, rec.HookRef);
        if (rec.SignalRef != LUA_NOREF) lua_unref(L, rec.SignalRef);

        lua_settop(L, top);
        lua_pushboolean(L, true);
        return 1;
    }
    inline void xq7lp(lua_State* s, int p2) { lua_settop(s, -p2 - 1); }

    static bool kv3wz(lua_State* s, int p1)
    {
        if (!lua_istable(s, p1))
            return false;
        lua_getfield(s, p1, "Connections");
        const bool r9 = lua_istable(s, -1);
        xq7lp(s, 1);
        return r9;
    }

    inline void mt9cd(lua_State* s, Closure* p3)
    {
        (void)p3;
        lua_clonefunction(s, -1);
    }

    inline void rn5bf(lua_State* s, int p4, int p5)
    {
        (void)s; (void)p4; (void)p5;
    }

    static int ty8hs(lua_State* s)
    {
        const int va1 = lua_gettop(s);
        lua_rawcheckstack(s, va1 + 12);

        lua_pushcclosure(s, Signals::getconnectionsV2, "getconnections", 0);
        lua_pushvalue(s, lua_upvalueindex(2));

        int vb2 = LUA_NOREF;
        int vc3 = LUA_NOREF;
        int vd4 = -1;
        bool ve5 = false;

        if (lua_pcall(s, 1, 1, 0) == LUA_OK && lua_type(s, -1) == LUA_TTABLE)
        {
            const int vf6 = lua_gettop(s);
            const int vg7 = static_cast<int>(lua_objlen(s, vf6));

            for (int n1 = 1; n1 <= vg7 && !ve5; ++n1)
            {
                lua_rawcheckstack(s, 4);
                lua_rawgeti(s, vf6, n1);
                const int vh8 = lua_gettop(s);

                if (lua_type(s, vh8) == LUA_TTABLE)
                {
                    lua_getfield(s, vh8, "Function");

                    if (lua_type(s, -1) == LUA_TFUNCTION &&
                        lua_rawequal(s, -1, lua_upvalueindex(4)))
                    {
                        vc3 = lua_ref(s, -1);
                        xq7lp(s, 1);

                        lua_pushvalue(s, vh8);
                        vb2 = lua_ref(s, -1);
                        xq7lp(s, 1);

                        vd4 = n1 - 1;
                        ve5 = true;
                    }
                    else
                    {
                        xq7lp(s, 1);
                    }
                }

                lua_settop(s, vh8 - 1);
            }

            lua_settop(s, vf6 - 1);
        }
        else
        {
            xq7lp(s, 1);
        }

        lua_createtable(s, 0, 3);
        const int vi9 = lua_gettop(s);

        if (ve5)
        {
            lua_getref(s, vb2);
            lua_setfield(s, vi9, "Connection");

            lua_getref(s, vc3);
            lua_setfield(s, vi9, "Function");

            lua_pushnumber(s, static_cast<double>(vd4));
            lua_setfield(s, vi9, "Index");

            lua_unref(s, vb2);
            lua_unref(s, vc3);
        }

        const int vj0 = lua_gettop(s);

        lua_rawcheckstack(s, va1 + 4);
        lua_pushvalue(s, lua_upvalueindex(1));
        lua_pushvalue(s, vi9);
        for (int n2 = 1; n2 <= va1; ++n2)
            lua_pushvalue(s, n2);

        if (lua_pcall(s, va1 + 1, LUA_MULTRET, 0) != LUA_OK)
        {
            lua_settop(s, 0);
            return 0;
        }

        const int vk1 = lua_gettop(s) - vj0;
        const bool vl2 = vk1 >= 1 && lua_toboolean(s, vj0 + 1) != 0;

        if (vl2)
        {
            lua_rawcheckstack(s, vk1 + 2);
            lua_pushvalue(s, lua_upvalueindex(3));
            for (int n3 = 2; n3 <= vk1; ++n3)
                lua_pushvalue(s, vj0 + n3);

            lua_pcall(s, vk1 - 1, 0, 0);
        }

        lua_settop(s, 0);
        return 0;
    }

    static bool IsSignalValue(lua_State* L, int index)
    {
        if (lua_type(L, index) != LUA_TUSERDATA)
            return false;

        const char* typeName = luaL_typename(L, index);
        return typeName && strcmp(typeName, "RBXScriptSignal") == 0;
    }

    inline int hooksignal(lua_State* L)
    {
        if (!IsSignalValue(L, 1))
            luaL_argerrorL(L, 1, "RBXScriptSignal is required sir");

        luaL_checktype(L, 2, LUA_TFUNCTION);

        void* key = SignalKey(L, 1);
        if (!key || SignalRecords.find(key) != SignalRecords.end())
        {

            lua_pushboolean(L, false);
            return 1;
        }

        const int top = lua_gettop(L);

        lua_pushcclosure(L, Signals::getconnectionsV2, "getconnections", 0);
        lua_pushvalue(L, 1);
        if (lua_pcall(L, 1, 1, 0) != LUA_OK || !lua_istable(L, -1))
        {
            lua_settop(L, top);
            lua_pushboolean(L, false);
            return 1;
        }

        const int connsIdx = lua_gettop(L);
        const int connCount = (int)lua_objlen(L, connsIdx);

        lua_createtable(L, connCount, 0);
        const int funcsIdx = lua_gettop(L);
        int saved = 0;

        for (int i = 1; i <= connCount; ++i)
        {
            lua_rawcheckstack(L, 8);
            lua_rawgeti(L, connsIdx, i);
            if (!lua_istable(L, -1))
            {
                lua_pop(L, 1);
                continue;
            }
            const int eIdx = lua_gettop(L);

            lua_getfield(L, eIdx, "ForeignState");
            const bool foreign = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
            if (foreign)
            {
                lua_pop(L, 1);
                continue;
            }

            lua_getfield(L, eIdx, "Function");
            if (!lua_isfunction(L, -1))
            {
                lua_pop(L, 2);
                continue;
            }

            ++saved;
            lua_rawseti(L, funcsIdx, saved);

            lua_getfield(L, eIdx, "Disconnect");
            if (lua_isfunction(L, -1))
            {
                lua_pushvalue(L, eIdx);
                if (lua_pcall(L, 1, 0, 0) != LUA_OK)
                    lua_pop(L, 1);
            }
            else
            {
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }

        lua_pushlightuserdata(L, key);
        lua_pushcclosure(L, SignalDispatcher, "SignalDispatcher", 1);
        const int dispIdx = lua_gettop(L);

        lua_getfield(L, 1, "Connect");
        if (!lua_isfunction(L, -1))
        {
            lua_settop(L, top);
            lua_pushboolean(L, false);
            return 1;
        }
        lua_pushvalue(L, 1);
        lua_pushvalue(L, dispIdx);
        if (lua_pcall(L, 2, 1, 0) != LUA_OK || lua_isnil(L, -1))
        {
            lua_settop(L, top);
            lua_pushboolean(L, false);
            return 1;
        }

        SignalRecord rec;
        lua_pushvalue(L, 1);
        rec.SignalRef = lua_ref(L, -1);
        lua_pop(L, 1);

        lua_pushvalue(L, funcsIdx);
        rec.FunctionsRef = lua_ref(L, -1);
        lua_pop(L, 1);

        lua_pushvalue(L, 2);
        rec.CallbackRef = lua_ref(L, -1);
        lua_pop(L, 1);

        rec.HookRef = lua_ref(L, -1);
        lua_pop(L, 1);

        SignalRecords[key] = rec;

        lua_settop(L, top);
        lua_pushboolean(L, true);
        return 1;
    }

    inline int iscclosure(lua_State* L)
    {

        if (!lua_isfunction(L, 1))
        {
            lua_pushboolean(L, false);
            return 1;
        }
        lua_pushboolean(L, lua_iscfunction(L, 1));
        return 1;
    }

    inline int islclosure(lua_State* L)
    {

        if (!lua_isfunction(L, 1))
        {
            lua_pushboolean(L, false);
            return 1;
        }
        lua_pushboolean(L, !lua_iscfunction(L, 1));
        return 1;
    }

    inline bool IsExecutorProto(Proto* proto)
    {
        if (!proto)
            return false;

        if (proto->userdata)
        {
            void* raw = proto->userdata.Get();
            if (raw && *static_cast<uintptr_t*>(raw) == MaxCapabilities)
                return true;
        }

        for (int i = 0; proto->p && i < proto->sizep; ++i)
        {
            if (IsExecutorProto(proto->p[i]))
                return true;
        }

        return false;
    }

    inline bool IsExecutorClosure(Closure* closure)
    {
        if (!closure)
            return false;

        if (Shared::ExecutorClosures.contains(closure) ||
            WrappedClosures.contains(closure) ||
            NewCClosureRefs.contains(closure) ||
            HookRecords.contains(closure))
        {
            return true;
        }

        if (!closure->isC)
            return IsExecutorProto(closure->l.p);

        if (closure->c.f == NewCClosureDispatcher ||
            closure->c.f == HookCDispatcher ||
            closure->c.f == HookLuaDispatcher)
        {
            return true;
        }

        for (Closure* registered : Runtime->function_array)
        {
            if (!registered)
                continue;

            if (registered == closure)
                return true;

            if (registered->isC && registered->c.f == closure->c.f)
                return true;
        }

        return false;
    }

    inline auto is_executor_closure(lua_State* rl) -> int
    {

        if (lua_type(rl, 1) != LUA_TFUNCTION) {
            lua_pushboolean(rl, false);
            return 1;
        }

        Closure* closure = clvalue(index2addr(rl, 1));
        lua_pushboolean(rl, IsExecutorClosure(closure));
        return 1;
    }

    inline int gettenv(lua_State* L) {

        lua_State* thread = L;
        if (lua_isthread(L, 1))
        {
            thread = lua_tothread(L, 1);
        }
        else if (!lua_isnoneornil(L, 1))
        {
            lua_pushnil(L);
            return 1;
        }

        if (!thread) {
            lua_pushnil(L);
            return 1;
        }

        if (thread == L) {
            lua_pushvalue(L, LUA_GLOBALSINDEX);
            return 1;
        }

        lua_pushvalue(thread, LUA_GLOBALSINDEX);
        lua_xmove(thread, L, 1);
        return 1;
    }

    inline int compareclosures(lua_State* L)
    {

        luaL_checktype(L, 1, LUA_TFUNCTION);
        luaL_checktype(L, 2, LUA_TFUNCTION);

        Closure* a = clvalue(index2addr(L, 1));
        Closure* b = clvalue(index2addr(L, 2));

        if (!a || !b) {
            lua_pushboolean(L, false);
            return 1;
        }

        bool same = false;
        if (a->isC && b->isC) {
            same = (a->c.f == b->c.f);
        }
        else if (!a->isC && !b->isC) {
            same = (a->l.p == b->l.p);
        }

        lua_pushboolean(L, same);
        return 1;
    }

    inline int setstackhidden(lua_State* L)
    {

        luaL_checkany(L, 1);
        const bool hidden = luaL_checkboolean(L, 2) != 0;

        if (lua_isnumber(L, 1))
        {
            const int level = (int)lua_tointeger(L, 1);
            if (level < 0)
                luaL_argerror(L, 1, "level must be non-negative");

            lua_Debug ar;
            if (!lua_getinfo(L, level, "f", &ar))
                luaL_argerror(L, 1, "level out of range");

            Closure* cl = nullptr;
            if (lua_isfunction(L, -1))
                cl = clvalue(index2addr(L, -1));
            lua_pop(L, 1);

            if (!cl) return 0;

            if (hidden)
            {

                HideClosure(L, cl);
                HiddenLevels.push_back({ L, level, cl });
            }
            else
            {
                UnhideClosure(L, cl);
                HiddenLevels.erase(
                    std::remove_if(HiddenLevels.begin(), HiddenLevels.end(),
                        [&](const HiddenLevel& hl) {
                            return hl.L == L && hl.cl == cl;
                        }),
                    HiddenLevels.end());
            }
            return 0;
        }

        luaL_checktype(L, 1, LUA_TFUNCTION);
        Closure* cl = clvalue(index2addr(L, 1));

        if (hidden)
            HideClosure(L, cl);
        else
            UnhideClosure(L, cl);

        return 0;
    }

    inline int ishiddenstack(lua_State* L)
    {
        if (lua_isfunction(L, 1))
        {
            Closure* cl = clvalue(index2addr(L, 1));
            lua_pushboolean(L, HiddenClosures.contains(cl) ? 1 : 0);
            return 1;
        }

        if (lua_isnumber(L, 1))
        {
            int level = luaL_checkinteger(L, 1);
            if (level < 0 || level >= int(L->ci - L->base_ci))
            {
                lua_pushboolean(L, 0);
                return 1;
            }

            CallInfo* ci = L->ci - level;
            if (ci && ttisfunction(ci->func))
            {
                Closure* cl = clvalue(ci->func);
                lua_pushboolean(L, HiddenClosures.contains(cl) ? 1 : 0);
                return 1;
            }

            lua_pushboolean(L, 0);
            return 1;
        }

        luaL_argerror(L, 1, "expected function or stack level");
        return 0;
    }

    inline int setname(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TFUNCTION);
        size_t len = 0;
        const char* name = luaL_checklstring(L, 2, &len);

        Closure* cl = clvalue(index2addr(L, 1));
        TString* ts = luaS_newlstr(L, name, len);

        if (cl->isC)
        {
            cl->c.debugname = ts;
            luaC_objbarrier(L, cl, ts);
        }
        else if (cl->l.p)
        {
            cl->l.p->debugname = ts;
            luaC_objbarrier(L, cl->l.p, ts);
        }

        return 0;
    }

    inline int newlclosure(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TFUNCTION);

        static std::string cachedBytecode;
        if (cachedBytecode.empty())
            cachedBytecode = Execution::CompileScript("local fn = ... return function(...) return fn(...) end");

        if (luau_load(L, "=newlclosure", cachedBytecode.data(), cachedBytecode.size(), 0) != LUA_OK)
            lua_error(L);

        Closure* loader = clvalue(index2addr(L, -1));
        if (loader && !loader->isC && loader->l.p)
        {
            task_scheduler::SetProtoCapabilities(loader->l.p, &MaxCapabilities);
            for (int i = 0; i < loader->l.p->sizep; ++i)
                task_scheduler::SetProtoCapabilities(loader->l.p->p[i], &MaxCapabilities);
        }

        lua_pushvalue(L, 1);
        lua_call(L, 1, 1);
        return 1;
    }

    static int hookproto(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TFUNCTION);
        luaL_checktype(L, 2, LUA_TFUNCTION);
        Closure* target = clvalue(index2addr(L, 1));
        if (target->isC)
            luaL_error(L, "hookproto: cannot hook a C closure");

        Proto* proto = target->l.p;

        lua_pushvalue(L, 2);
        int hookRef = lua_ref(L, -1);
        lua_pop(L, 1);

        struct ProtoBackup { Instruction* code; const Instruction* codeentry; int sizecode; uint8_t maxstacksize; };
        static std::unordered_map<Proto*, ProtoBackup> s_protoBackups;

        auto bk = s_protoBackups.find(proto);
        if (bk != s_protoBackups.end())
        {

            for (auto& kv : HookProtoRecords) { if (kv.first->code == proto->code) { lua_unref(L, kv.second); kv.second = hookRef; break; } }
            push_clone(L, target);
            return 1;
        }

        s_protoBackups[proto] = { proto->code, proto->codeentry, proto->sizecode, proto->maxstacksize };

        Proto* dispatcher = make_hook_dispatcher_proto(L, proto);
        HookProtoRecords[dispatcher] = hookRef;

        proto->code = dispatcher->code;
        proto->codeentry = dispatcher->codeentry;
        proto->sizecode = dispatcher->sizecode;
        proto->maxstacksize = dispatcher->maxstacksize;

        push_clone(L, target);
        return 1;
    }

    static int isprotohooked(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TFUNCTION);
        Closure* cl = clvalue(index2addr(L, 1));
        if (cl->isC) { lua_pushboolean(L, false); return 1; }

        Proto* proto = cl->l.p;
        bool hooked = false;
        for (auto& kv : HookProtoRecords) { if (kv.first->code == proto->code) { hooked = true; break; } }
        lua_pushboolean(L, hooked);
        return 1;
    }

    static int restoreproto(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TFUNCTION);
        Closure* cl = clvalue(index2addr(L, 1));
        if (cl->isC) { lua_pushboolean(L, false); return 1; }
        Proto* proto = cl->l.p;

        Proto* dispatcher = nullptr;
        for (auto& kv : HookProtoRecords) { if (kv.first->code == proto->code) { dispatcher = kv.first; break; } }

        if (dispatcher)
        {
            if (HookProtoRecords[dispatcher] != LUA_NOREF) lua_unref(L, HookProtoRecords[dispatcher]);
            HookProtoRecords.erase(dispatcher);
        }

        struct ProtoBackup { Instruction* code; const Instruction* codeentry; int sizecode; uint8_t maxstacksize; };
        static std::unordered_map<Proto*, ProtoBackup> s_protoBackups;
        auto bk = s_protoBackups.find(proto);
        if (bk != s_protoBackups.end())
        {
            proto->code = bk->second.code;
            proto->codeentry = bk->second.codeentry;
            proto->sizecode = bk->second.sizecode;
            proto->maxstacksize = bk->second.maxstacksize;
            s_protoBackups.erase(bk);
            lua_pushboolean(L, true);
        }
        else
        {
            lua_pushboolean(L, false);
        }
        return 1;
    }

    static int getfunctionreferences(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TFUNCTION);
        Closure* target = clvalue(index2addr(L, 1));
        if (target->isC) { lua_newtable(L); return 1; }
        Proto* proto = target->l.p;

        lua_newtable(L);

        struct Ctx { lua_State* L; Proto* proto; int idx; };
        Ctx ctx { L, proto, 1 };

        const auto oldThreshold = L->global->GCthreshold;
        L->global->GCthreshold = SIZE_MAX;

        luaM_visitgco(L, &ctx, [](void* vctx, lua_Page*, GCObject* obj) -> bool {
            if (obj->gch.tt != LUA_TFUNCTION) return false;
            auto* c = static_cast<Ctx*>(vctx);
            Closure* cl = (Closure*)obj;
            if (isdead(c->L->global, obj)) return false;
            if (!cl->isC && cl->l.p == c->proto)
            {
                c->L->top->value.gc = obj;
                c->L->top->tt = LUA_TFUNCTION;
                incr_top(c->L);
                lua_rawseti(c->L, -2, c->idx++);
            }
            return false;
        });

        L->global->GCthreshold = oldThreshold;
        return 1;
    }

    void register_lib(lua_State* L);
}
