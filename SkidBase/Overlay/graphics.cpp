#include "graphics.h"
#include "render_chain.h"
#include <Engine/task_scheduler/task_scheduler.hpp>
#include <Engine/environment/libs/drawing/drawing.hpp>
#include <Engine/environment/libs/drawingimmediate/drawingimmediate.hpp>
#include <Support/Log.hpp>
#include <Support/Globals.hpp>
#include <algorithm>

#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

#include <imgui/addons/imgui_notify.h>

using module::core::render::graphics;

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

float module::core::render::c_graphics::dpi_scale = 1.0f;

namespace
{
    template<typename T>
    void release_probe_reference(T*& object)
    {
        T* owned = object;
        object = nullptr;
        if (!owned) return;
        __try { owned->Release(); }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    bool acquire_render_device(IDXGISwapChain* swapchain, DXGI_SWAP_CHAIN_DESC& desc,
        ID3D11Device*& device, ID3D11DeviceContext*& context)
    {
        device = nullptr;
        context = nullptr;
        desc = {};
        bool acquired = false;

        __try
        {
            if (SUCCEEDED(swapchain->GetDesc(&desc)) && IsWindow(desc.OutputWindow) &&
                SUCCEEDED(swapchain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device))) && device)
            {
                device->GetImmediateContext(&context);
                acquired = context != nullptr;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { acquired = false; }
        if (!acquired)
        {
            release_probe_reference(context);
            release_probe_reference(device);
        }
        return acquired;
    }
}

namespace
{

    ID3D11RenderTargetView* resolve_backbuffer_rtv(IDXGISwapChain* swapchain,
        ID3D11Device* device, ID3D11RenderTargetView** cached)
    {
        if (!swapchain || !device) return nullptr;
        if (*cached) return *cached;
        __try
        {
            ID3D11Texture2D* backbuffer = nullptr;
            if (SUCCEEDED(swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D),
                reinterpret_cast<void**>(&backbuffer))) && backbuffer)
            {
                device->CreateRenderTargetView(backbuffer, nullptr, cached);
                backbuffer->Release();
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { *cached = nullptr; }
        return *cached;
    }
}

ID3D11Device* module::core::render::c_graphics::get_device()
{
    return graphics->d3d11_device;
}

void module::core::render::c_graphics::initialize()
{
    if (is_initialized)
        return;

    detail::SwapChainCandidate candidate{};
    DXGI_SWAP_CHAIN_DESC desc{};
    ID3D11Device* acquired_device = nullptr;
    ID3D11DeviceContext* acquired_context = nullptr;
    bool ready = false;
    constexpr size_t maximum_attempts = 300;
    for (size_t attempt = 0; attempt < maximum_attempts; ++attempt)
    {
        const uintptr_t render_job = task_scheduler::GetJobByTypeName("RenderJob");
        if (detail::resolve_swapchain(render_job, candidate) &&
            acquire_render_device(candidate.swapchain, desc, acquired_device, acquired_context))
        {
            ready = true;
            break;
        }
        Sleep(100);
    }
    if (!ready)
    {
        LOGF("Graphics", "RenderJob swapchain was not ready after 30 seconds; initialization skipped");
        return;
    }
    swapchain = candidate.swapchain;
    window_handle = desc.OutputWindow;
    d3d11_device = acquired_device;
    d3d11_devicecontext = acquired_context;

    void** orig_vtable = candidate.vtable;
    constexpr size_t vtable_size = 18;

    static void** shadow_vtable = nullptr;
    if (!shadow_vtable)
    {
        shadow_vtable = new void* [vtable_size];
        memcpy(shadow_vtable, orig_vtable, sizeof(void*) * vtable_size);
    }

    org_present = reinterpret_cast<present_t>(orig_vtable[8]);
    shadow_vtable[8] = reinterpret_cast<void*>(&hk_present);

    org_present1 = reinterpret_cast<present1_t>(orig_vtable[22]);
    shadow_vtable[22] = reinterpret_cast<void*>(&hk_present1);

    org_resize_buffer = reinterpret_cast<resize_buffer_t>(orig_vtable[13]);
    shadow_vtable[13] = reinterpret_cast<void*>(&hk_resize_buffers);

    *reinterpret_cast<void***>(swapchain) = shadow_vtable;

    org_window_proc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(window_handle, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&hk_wndproc)));

    is_initialized = true;
    LOGF("Graphics", "Renderer initialized with the current RenderView offsets");
}

bool module::core::render::c_graphics::initialize_imgui()
{
    ImGui::CreateContext();

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.ConfigDockingWithShift = false;
    io.ConfigDockingTransparentPayload = true;
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;

    HDC hdc = GetDC(window_handle);
    int dpi = GetDeviceCaps(hdc, LOGPIXELSX);
    ReleaseDC(window_handle, hdc);
    dpi_scale = dpi / 96.0f;

    if (!resolve_backbuffer_rtv(swapchain, d3d11_device, &d3d11_rendertargetview))
        return false;

    ImGui_ImplWin32_Init(window_handle);
    ImGui_ImplDX11_Init(d3d11_device, d3d11_devicecontext);

    static auto font_exists = [](const char* path) -> bool
    {
        const DWORD attributes = GetFileAttributesA(path);
        return attributes != INVALID_FILE_ATTRIBUTES;
    };

    static const ImWchar ui_ranges[] = {
        0x0020, 0x00FF,
        0x0100, 0x024F,
        0x0370, 0x03FF,
        0x0400, 0x04FF,
        0x2000, 0x206F,
        0x20A0, 0x20CF,
        0x2190, 0x21FF,
        0x2200, 0x22FF,
        0x2500, 0x257F,
        0,
    };
    static const ImWchar icon_ranges[] = {
        0xE700, 0xEC00,
        0,
    };

    const float font_size = 15.0f * dpi_scale;

    ImFontConfig main_cfg;
    main_cfg.OversampleH = 2;
    main_cfg.OversampleV = 1;
    main_cfg.PixelSnapH = true;

    ImFont* ui_font = nullptr;
    if (font_exists("C:\\Windows\\Fonts\\segoeui.ttf"))
        ui_font = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", font_size, &main_cfg, ui_ranges);

    if (!ui_font)
        io.Fonts->AddFontDefault();

    if (font_exists("C:\\Windows\\Fonts\\segmdl2.ttf"))
    {
        ImFontConfig icon_cfg;
        icon_cfg.MergeMode = true;
        icon_cfg.PixelSnapH = true;
        io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segmdl2.ttf", font_size, &icon_cfg, icon_ranges);
    }

    if (font_exists("C:\\Windows\\Fonts\\consola.ttf"))
    {
        ImFontConfig mono_cfg;
        mono_cfg.OversampleH = 2;
        mono_cfg.PixelSnapH = true;
        io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\consola.ttf", 14.0f * dpi_scale, &mono_cfg, ui_ranges);
    }

    io.Fonts->Build();

    ImGuiStyle& style = ImGui::GetStyle();

    style.WindowPadding = ImVec2(16.0f, 12.0f);
    style.FramePadding = ImVec2(10.0f, 5.0f);
    style.CellPadding = ImVec2(8.0f, 4.0f);
    style.ItemSpacing = ImVec2(10.0f, 8.0f);
    style.ItemInnerSpacing = ImVec2(8.0f, 6.0f);
    style.IndentSpacing = 16.0f;
    style.ScrollbarSize = 9.0f;
    style.GrabMinSize = 9.0f;

    style.WindowRounding = 6.0f;
    style.ChildRounding = 5.0f;
    style.FrameRounding = 4.0f;
    style.PopupRounding = 6.0f;
    style.ScrollbarRounding = 6.0f;
    style.GrabRounding = 4.0f;
    style.TabRounding = 4.0f;

    style.WindowBorderSize = 1.0f;
    style.ChildBorderSize = 1.0f;
    style.PopupBorderSize = 1.0f;
    style.FrameBorderSize = 0.0f;

    style.Alpha = 1.0f;
    style.AntiAliasedLines = true;
    style.AntiAliasedFill = true;

    style.WindowTitleAlign = ImVec2(0.0f, 0.5f);

    ImVec4* colors = style.Colors;
    colors[ImGuiCol_Text] = ImVec4(0.92f, 0.92f, 0.93f, 1.00f);
    colors[ImGuiCol_TextDisabled] = ImVec4(0.50f, 0.51f, 0.53f, 1.00f);
    colors[ImGuiCol_WindowBg] = ImVec4(0.020f, 0.020f, 0.020f, 1.00f);
    colors[ImGuiCol_ChildBg] = ImVec4(0.024f, 0.024f, 0.024f, 1.00f);
    colors[ImGuiCol_PopupBg] = ImVec4(0.032f, 0.032f, 0.032f, 1.00f);
    colors[ImGuiCol_Border] = ImVec4(1.00f, 1.00f, 1.00f, 0.08f);
    colors[ImGuiCol_BorderShadow] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_FrameBg] = ImVec4(1.00f, 1.00f, 1.00f, 0.045f);
    colors[ImGuiCol_FrameBgHovered] = ImVec4(1.00f, 1.00f, 1.00f, 0.075f);
    colors[ImGuiCol_FrameBgActive] = ImVec4(1.00f, 1.00f, 1.00f, 0.11f);
    colors[ImGuiCol_TitleBg] = ImVec4(0.020f, 0.020f, 0.020f, 1.00f);
    colors[ImGuiCol_TitleBgActive] = ImVec4(0.038f, 0.038f, 0.038f, 1.00f);
    colors[ImGuiCol_TitleBgCollapsed] = ImVec4(0.020f, 0.020f, 0.020f, 1.00f);
    colors[ImGuiCol_MenuBarBg] = ImVec4(0.024f, 0.024f, 0.024f, 1.00f);
    colors[ImGuiCol_ScrollbarBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_ScrollbarGrab] = ImVec4(1.00f, 1.00f, 1.00f, 0.12f);
    colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(1.00f, 1.00f, 1.00f, 0.20f);
    colors[ImGuiCol_ScrollbarGrabActive] = ImVec4(1.00f, 1.00f, 1.00f, 0.28f);
    colors[ImGuiCol_CheckMark] = ImVec4(0.92f, 0.92f, 0.93f, 1.00f);
    colors[ImGuiCol_SliderGrab] = ImVec4(0.80f, 0.80f, 0.82f, 1.00f);
    colors[ImGuiCol_SliderGrabActive] = ImVec4(0.95f, 0.95f, 0.96f, 1.00f);
    colors[ImGuiCol_Button] = ImVec4(1.00f, 1.00f, 1.00f, 0.055f);
    colors[ImGuiCol_ButtonHovered] = ImVec4(1.00f, 1.00f, 1.00f, 0.11f);
    colors[ImGuiCol_ButtonActive] = ImVec4(1.00f, 1.00f, 1.00f, 0.16f);
    colors[ImGuiCol_Header] = ImVec4(1.00f, 1.00f, 1.00f, 0.07f);
    colors[ImGuiCol_HeaderHovered] = ImVec4(1.00f, 1.00f, 1.00f, 0.11f);
    colors[ImGuiCol_HeaderActive] = ImVec4(1.00f, 1.00f, 1.00f, 0.15f);
    colors[ImGuiCol_Separator] = ImVec4(1.00f, 1.00f, 1.00f, 0.07f);
    colors[ImGuiCol_SeparatorHovered] = ImVec4(1.00f, 1.00f, 1.00f, 0.16f);
    colors[ImGuiCol_SeparatorActive] = ImVec4(1.00f, 1.00f, 1.00f, 0.24f);
    colors[ImGuiCol_ResizeGrip] = ImVec4(1.00f, 1.00f, 1.00f, 0.00f);
    colors[ImGuiCol_ResizeGripHovered] = ImVec4(1.00f, 1.00f, 1.00f, 0.12f);
    colors[ImGuiCol_ResizeGripActive] = ImVec4(1.00f, 1.00f, 1.00f, 0.20f);
    colors[ImGuiCol_Tab] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_TabHovered] = ImVec4(1.00f, 1.00f, 1.00f, 0.08f);
    colors[ImGuiCol_TabActive] = ImVec4(1.00f, 1.00f, 1.00f, 0.10f);
    colors[ImGuiCol_TabUnfocused] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_TabUnfocusedActive] = ImVec4(1.00f, 1.00f, 1.00f, 0.06f);
    colors[ImGuiCol_PlotLines] = ImVec4(0.85f, 0.85f, 0.86f, 1.00f);
    colors[ImGuiCol_PlotLinesHovered] = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
    colors[ImGuiCol_PlotHistogram] = ImVec4(0.75f, 0.75f, 0.77f, 1.00f);
    colors[ImGuiCol_PlotHistogramHovered] = ImVec4(0.92f, 0.92f, 0.93f, 1.00f);
    colors[ImGuiCol_TableHeaderBg] = ImVec4(1.00f, 1.00f, 1.00f, 0.04f);
    colors[ImGuiCol_TableBorderStrong] = ImVec4(1.00f, 1.00f, 1.00f, 0.12f);
    colors[ImGuiCol_TableBorderLight] = ImVec4(1.00f, 1.00f, 1.00f, 0.06f);
    colors[ImGuiCol_TableRowBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_TableRowBgAlt] = ImVec4(1.00f, 1.00f, 1.00f, 0.03f);
    colors[ImGuiCol_TextSelectedBg] = ImVec4(1.00f, 1.00f, 1.00f, 0.16f);
    colors[ImGuiCol_DragDropTarget] = ImVec4(0.95f, 0.95f, 0.96f, 0.90f);
    colors[ImGuiCol_NavHighlight] = ImVec4(1.00f, 1.00f, 1.00f, 0.24f);
    colors[ImGuiCol_NavWindowingHighlight] = ImVec4(1.00f, 1.00f, 1.00f, 0.70f);
    colors[ImGuiCol_NavWindowingDimBg] = ImVec4(0.02f, 0.02f, 0.02f, 0.40f);
    colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0.02f, 0.02f, 0.02f, 0.55f);

    style.ScaleAllSizes(dpi_scale);

    return true;
}

static void render_frame(IDXGISwapChain* swapchain)
{

    if (!graphics->is_imgui_initialized)
    {
        static int attempts = 0;
        if (attempts < 600)
        {
            ++attempts;
            graphics->is_imgui_initialized = graphics->initialize_imgui();
        }
        if (!graphics->is_imgui_initialized)
            return;
    }

    if (swapchain != graphics->swapchain)
    {
        graphics->safe_release(graphics->d3d11_rendertargetview);
        graphics->swapchain = swapchain;
    }
    ID3D11RenderTargetView* game_rtv =
        resolve_backbuffer_rtv(graphics->swapchain, graphics->d3d11_device, &graphics->d3d11_rendertargetview);

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    Drawing::RenderAll(ImGui::GetBackgroundDrawList());
    DrawingImmediate::RenderOverlay();


    ImGui::RenderNotifications();

    static bool welcomeShown = false;
    static double welcomeStart = -1.0;
    if (!welcomeShown && Shared::IsInitializedOnGame.load())
    {
        welcomeShown = true;
        welcomeStart = ImGui::GetTime();
    }
    if (welcomeStart >= 0.0)
    {
        const float elapsed = static_cast<float>(ImGui::GetTime() - welcomeStart);
        const float fadeIn = std::clamp(elapsed / 0.35f, 0.0f, 1.0f);
        const float fadeOut = std::clamp((3.0f - elapsed) / 1.0f, 0.0f, 1.0f);
        const float t = (std::min)(fadeIn, fadeOut);
        const float alpha = t * t * (3.0f - 2.0f * t);
        if (elapsed >= 3.0f) welcomeStart = -1.0;
        else
        {
            ImGuiViewport* viewport = ImGui::GetMainViewport();
            const ImVec2 min = viewport->Pos;
            const ImVec2 bottomRight(min.x + viewport->Size.x, min.y + viewport->Size.y);
            ImDrawList* draw = ImGui::GetForegroundDrawList(viewport);
            draw->PushClipRect(min, bottomRight, true);
            draw->AddRectFilled(min, bottomRight, IM_COL32(0, 0, 0, static_cast<int>(160.0f * alpha)));
            const char* text = "SkidBase V2";
            ImFont* font = ImGui::GetFont();
            float fontSize = 26.0f * graphics->dpi_scale;
            ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text);
            if (textSize.x > viewport->Size.x - 40.0f && textSize.x > 0.0f)
            {
                fontSize *= (std::max)(0.1f, (viewport->Size.x - 40.0f) / textSize.x);
                textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text);
            }
            const ImVec2 position(min.x + (viewport->Size.x - textSize.x) * 0.5f,
                min.y + (viewport->Size.y - textSize.y) * 0.5f - (1.0f - alpha) * 10.0f * graphics->dpi_scale);
            draw->AddText(font, fontSize, position, IM_COL32(240, 240, 240, static_cast<int>(255.0f * alpha)), text);
            draw->PopClipRect();
        }
    }

    ImGui::Render();

    if (game_rtv && ImGui::GetDrawData() && ImGui::GetDrawData()->TotalVtxCount > 0)
    {
        graphics->d3d11_devicecontext->OMSetRenderTargets(1, &game_rtv, nullptr);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    }

}

HRESULT WINAPI module::core::render::c_graphics::hk_present(IDXGISwapChain* swapchain, UINT sync, UINT flags)
{
    render_frame(swapchain);
    return graphics->org_present(swapchain, sync, flags);
}

HRESULT WINAPI module::core::render::c_graphics::hk_present1(IDXGISwapChain1* swapchain, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* params)
{
    render_frame(reinterpret_cast<IDXGISwapChain*>(swapchain));
    if (!graphics->org_present1)
        return S_OK;
    return graphics->org_present1(swapchain, sync, flags, params);
}

HRESULT WINAPI module::core::render::c_graphics::hk_resize_buffers(IDXGISwapChain* swapchain, UINT buffer_count, UINT width, UINT height, DXGI_FORMAT fmt, UINT flags)
{

    if (graphics->swapchain && swapchain == graphics->swapchain)
        graphics->safe_release(graphics->d3d11_rendertargetview);
    HRESULT hr = graphics->org_resize_buffer(swapchain, buffer_count, width, height, fmt, flags);

    DXGI_SWAP_CHAIN_DESC desc{};
    if (SUCCEEDED(swapchain->GetDesc(&desc)) && desc.OutputWindow && desc.OutputWindow != graphics->window_handle)
    {
        graphics->window_handle = desc.OutputWindow;
        graphics->org_window_proc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(graphics->window_handle, GWLP_WNDPROC,
                reinterpret_cast<LONG_PTR>(&hk_wndproc)));
    }

    return hr;
}

LRESULT CALLBACK module::core::render::c_graphics::hk_wndproc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (msg == WM_DPICHANGED)
    {
        dpi_scale = LOWORD(wparam) / 96.0f;
    }

    if (ImGui::GetCurrentContext())
    {
        __try
        {
            if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wparam, lparam))
                return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    if (!graphics->org_window_proc)
        return DefWindowProcW(hwnd, msg, wparam, lparam);

    return CallWindowProc(graphics->org_window_proc, hwnd, msg, wparam, lparam);
}
