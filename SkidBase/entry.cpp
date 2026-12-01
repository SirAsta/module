#include <Support/Utils.hpp>
#include <Support/Globals.hpp>
#include <Support/Log.hpp>
#include <Support/Communication/Communication.hpp>
#include <Engine/task_scheduler/task_scheduler.hpp>
#include <Support/TPHandler.hpp>
#include <Overlay/graphics.h>
#include <Engine/environment/libs/raknet/raknet.hpp>
#include <CrashHandler.hpp>

#include <filesystem>
#include <thread>
#include <windows.h>

void raknetwatcher() {
    while (true) {
        uintptr_t RakNet = 0;
        while (!(RakNet = task_scheduler::GetJobByTypeName("Net Peer Send"))) {
            Sleep(250);
        }

        Raknet::InitializeHook(RakNet);

        while (task_scheduler::GetJobByTypeName("Net Peer Send") != 0) {

        }

        Raknet::ResetHook();
    }
}

void MainThread(HMODULE hModule)
{
    LOGF("Module", "SkidBase V2 build (diag10: client Luau FFlag mirror + stages 8/9/10) started; pid=%lu", GetCurrentProcessId());

    char modulePath[MAX_PATH] = {};
    {
        HMODULE self = nullptr;
        GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(&MainThread), &self);
        GetModuleFileNameA(self, modulePath, MAX_PATH);
    }

    std::filesystem::path binDir = std::filesystem::path(modulePath).parent_path();
    std::filesystem::path appRoot = binDir.parent_path();

    Shared::workspace_folder = appRoot / "Workspace";
    Shared::autoexecute_folder = appRoot / "AutoExecute";
    Shared::scripts_folder = appRoot / "Scripts";
    Shared::scripts_executed_folder = appRoot / "Scripts" / "ScriptsExecuted";

    {
        std::error_code ec;
        std::filesystem::create_directories(Shared::workspace_folder, ec);
        std::filesystem::create_directories(Shared::autoexecute_folder, ec);
        std::filesystem::create_directories(Shared::scripts_folder, ec);
        std::filesystem::create_directories(Shared::scripts_executed_folder, ec);
    }

    LOGF("Module", "workspace=%s autoexecute=%s scripts=%s scriptsexecuted=%s",
        Shared::workspace_folder.string().c_str(),
        Shared::autoexecute_folder.string().c_str(),
        Shared::scripts_folder.string().c_str(),
        Shared::scripts_executed_folder.string().c_str());

    Communication::Initialize();

    TpHandler::Initialize();

    std::thread([]() {
        module::core::render::graphics->initialize();
    }).detach();

}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD  ul_reason_for_call, LPVOID lpReserved)
{
    if (ul_reason_for_call == DLL_PROCESS_ATTACH)
    {

        DisableThreadLibraryCalls(hModule);

        CrashHandler::Initialize();

        std::thread(MainThread, hModule).detach();
    }

    return TRUE;
}
