#pragma once

#include <lstate.h>
#include <cstdint>

namespace Actor
{

    constexpr uintptr_t ParallelFlag = 0x545;
    constexpr uintptr_t Parent = 0x68;

    static int funcnameinc = 0;

    int run_on_actor(lua_State* L);
    int isparallel(lua_State* L);
    int getactors(lua_State* L);
    int getdeletedactors(lua_State* L);
    int create_comm_channel(lua_State* L);
    int get_comm_channel(lua_State* L);

    void ScanForActorScripts();

    void register_lib(lua_State* L);
}
