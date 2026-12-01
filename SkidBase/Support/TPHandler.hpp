#pragma once
#include <Windows.h>
#include <thread>
#include <atomic>
#include <Support/Utils.hpp>
#include <Support/Globals.hpp>
#include <Engine/task_scheduler/task_scheduler.hpp>
#include <Overlay/Render.hpp>

namespace TpHandler
{
    inline void Initialize()
    {
        static std::atomic<bool> running{ false };
        if (running.exchange(true))
            return;

        std::thread([]() {
#ifdef _DEBUG
            OutputDebugStringA("[SkidBase V2] TpHandler: starting\n");
#endif
            Render::AddConsoleLog("INFO", "TpHandler", "Starting TeleportHandler...");

            task_scheduler::TeleportHandler();

        }).detach();
    }
}
