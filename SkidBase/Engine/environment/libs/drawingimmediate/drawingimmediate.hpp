#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>
#include <imgui.h>
#include <lstate.h>
#include <lualib.h>

namespace DrawingImmediate
{

    struct PaintCallback
    {
        int ref = LUA_NOREF;
        int zIndex = 0;
    };

    struct PaintPaintPaint
    {
        int zIndex = 0;
        ImDrawList* drawList = nullptr;
    };

    struct PaintHandle
    {
        int zIndex = 0;
        struct Conn { int id; int ref; };
        std::vector<Conn> connections;
    };

    extern std::vector<PaintCallback> g_PaintCallbacks;
    extern std::mutex g_PaintMutex;

    extern std::atomic<bool> g_InPaint;
    extern PaintPaintPaint g_CurrentPaint;

    extern int g_ScreenWidth;
    extern int g_ScreenHeight;

    bool IsInPaint();
    void Render(lua_State* L);
    void RenderOverlay();
    void ClearAll();

    int L_PH_Connect(lua_State* L);
    int L_PH_Disconnect(lua_State* L);
    int L_PH_Clear(lua_State* L);

    int L_GetPaint(lua_State* L);

    int L_Line(lua_State* L);
    int L_Circle(lua_State* L);
    int L_FilledCircle(lua_State* L);
    int L_Triangle(lua_State* L);
    int L_FilledTriangle(lua_State* L);
    int L_Rectangle(lua_State* L);
    int L_FilledRectangle(lua_State* L);
    int L_Quad(lua_State* L);
    int L_FilledQuad(lua_State* L);
    int L_Text(lua_State* L);
    int L_OutlinedText(lua_State* L);

    void register_lib(lua_State* L);
}
