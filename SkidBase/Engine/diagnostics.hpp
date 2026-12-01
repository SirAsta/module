#pragma once

namespace Diagnostics
{
    inline thread_local const char* Stage = "idle";

    inline thread_local const char* Callback = "";

    inline void SetStage(const char* stage)
    {
        Stage = stage;
    }

    inline const char* GetStage()
    {
        return Stage;
    }

    inline void SetCallback(const char* callback)
    {
        Callback = callback ? callback : "";
    }

    inline const char* GetCallback()
    {
        return Callback;
    }
}
