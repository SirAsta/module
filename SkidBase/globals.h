#pragma once

#include <Support/Globals.hpp>
#include <Engine/update.hpp>

struct globals_bridge_t
{
    lua_State*& exploit_thread = Shared::ExploitThread;
    std::vector<std::string>& execution_queue = Shared::ExecutionRequests;
};

inline globals_bridge_t globals;

namespace module::update::task_scheduler
{
    inline uintptr_t pointer = Offsets::Scheduler::TaskScheduler;
}
