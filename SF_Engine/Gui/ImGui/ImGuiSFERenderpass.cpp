#include "ImGuiSFERenderpass.hpp"

#include <stdexcept>

#include <Engine/Engine.hpp>
#include <Engine/Log/Log.hpp>
#include <Platform/Windowing/WindowManager.hpp>
#include <Rendering/RHI/Device.hpp>

#include <SDL3/SDL.h>
#include <tracy/Tracy.hpp>

#include <Configuration/Default/ImGuiDefault.hpp>
#include "CedricGuillemet/ImGuizmo.h"
#include "epezent/ImPlot.hpp"

namespace SF::Engine
{
    ImGuiSFERenderpass::~ImGuiSFERenderpass() { Shutdown(); }

    void ImGuiSFERenderpass::Declare(PassBuilder &b)
    {
        // Draws on top of whatever the graph already put on the backbuffer. Writing the backbuffer makes this a cull
        // root; SideEffect() just says so explicitly.
        b.WriteColor(b.Backbuffer(), 0);
        b.SideEffect();

        Init(b.Targets());
    }

    void ImGuiSFERenderpass::Init(const RenderTargetFormats &targets)
    {
        if (s_backendInitialized)
        {
            // Another instance already owns the context; this one is a duplicate and must not re-initialize anything.
            Log::Error("[ImGui Pass Backend] ImGui Backend tried initializing, but was previously initialized!");
            return;
        }

        if (targets.color.empty())
            throw std::runtime_error("ImGuiSFERenderpass: the pass has no colour attachment");

        RHI::Device &device = RHI::MainDevice();

        const auto *window = WindowManager::Get()->GetWindow(0);
        if (!window)
            throw std::runtime_error("ImGuiSFERenderpass: no window available");

        SDL_Window *wnd = window->GetWindow();
        if (!wnd)
            throw std::runtime_error("ImGuiSFERenderpass: null wnd");

        ImGui::CreateContext();
        ImGuiIO &io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
        ImGui::StyleColorsDark();

        // The platform side is renderer-agnostic; the renderer side is the RHI backend.
        if (!ImGui_ImplSDL3_InitForOther(wnd))
            throw std::runtime_error("ImGuiSFERenderpass: ImGui_ImplSDL3_InitForOther failed");

        // No render pass object: ImGui's pipeline is built from the attachment formats of this pass.
        ImGui_ImplRhi_InitInfo initInfo;
        initInfo.Device             = &device;
        initInfo.ColorFormat        = targets.color.front();
        initInfo.DepthFormat        = targets.depth;
        initInfo.Samples            = 1; // the backbuffer is never MSAA
        initInfo.ShaderPath         = GetExecutablePath() / "Shaders/ImGui/ImGui.shader";
        initInfo.InstallImGuiBridge = true; // engine images ask the RHI for an ImGui texture id

        if (!ImGui_ImplRhi_Init(initInfo))
        {
            ImGui_ImplSDL3_Shutdown();
            ImGui::DestroyContext();
            throw std::runtime_error("ImGuiSFERenderpass: ImGui_ImplRhi_Init failed");
        }

        initialized_         = true;
        s_backendInitialized = true;

        ImGuiDefaultStyle::SetStyle();
    }

    void ImGuiSFERenderpass::Shutdown()
    {
        if (!initialized_)
            return;

        // ImGui_ImplRhi_Shutdown waits for the device and clears RHI::ImGuiBridge.
        ImGui_ImplRhi_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();

        initialized_         = false;
        s_backendInitialized = false;
    }

    void ImGuiSFERenderpass::BuildUI()
    {
        ZoneScopedN("ImGui BuildUI");
        if (drawCallback_)
            drawCallback_();
    }

    void ImGuiSFERenderpass::Execute(PassContext &ctx)
    {
        if (!initialized_)
            return;

        {
            ZoneScopedN("ImGui NewFrame");
            ImGui_ImplRhi_NewFrame();
            ImGui_ImplSDL3_NewFrame();
            ImGui::NewFrame();
            ImGuizmo::BeginFrame();
        }

        {
            ZoneScopedN("ImGui DockSpace");
            ImGui::DockSpaceOverViewport(0u, ImGui::GetMainViewport(), ImGuiDockNodeFlags_PassthruCentralNode);
        }
        BuildUI();

        {
            ZoneScopedN("ImGui::Render");
            ImGui::Render();
        }

        // The graph has opened the dynamic-rendering scope over the backbuffer and set viewport + scissor; ImGui
        // records straight into the same command list.
        if (ImDrawData *drawData = ImGui::GetDrawData(); drawData && drawData->TotalVtxCount > 0)
        {
            ZoneScopedN("ImGui_ImplRhi_RenderDrawData");
            ImGui_ImplRhi_RenderDrawData(drawData, ctx.Cmd());
        }
    }
} // namespace SF::Engine
