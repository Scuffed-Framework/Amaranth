#pragma once

#include <Rendering/FrameGraph/FrameGraphPass.hpp>

#include <Gui/ImGui/ImGuiImplRhi.hpp>
#include <Gui/ImGui/ocornut/imgui.h>
#include <Gui/ImGui/ocornut/imgui_impl_sdl3.h>

#include <functional>

namespace SF::Engine
{
    /**
     * @brief Dear ImGui as a frame graph pass: draws the UI over the backbuffer.
     *
     * Declare it AFTER whatever writes the backbuffer (the composite): the graph orders backbuffer writers by
     * declaration order. It loads the backbuffer, so it composites on top.
     *
     *     renderer.AddPass<ImGuiSFERenderpass>("ImGui");
     *     renderer.GetPass<ImGuiSFERenderpass>()->SetDrawCallback([] { ImGui::ShowDemoWindow(); });
     *
     * The renderer is ImGui_ImplRhi (Gui/ImGui/ImGuiImplRhi.*), which only talks to the RHI, so it works on every RHI
     * backend. It also installs RHI::ImGuiBridge so engine images can get ImGui texture ids without the RHI
     * depending on ImGui.
     */
    class ImGuiSFERenderpass : public RenderPass
    {
    public:
        using DrawCallback = std::function<void()>;

        ImGuiSFERenderpass() = default;
        ~ImGuiSFERenderpass() override;

        ImGuiSFERenderpass(const ImGuiSFERenderpass &)            = delete;
        ImGuiSFERenderpass &operator=(const ImGuiSFERenderpass &) = delete;

        void Declare(PassBuilder &b) override;
        void Execute(PassContext &ctx) override;

        void SetDrawCallback(DrawCallback cb) { drawCallback_ = std::move(cb); }

    protected:
        /// Override to build ImGui windows without using a callback.
        virtual void BuildUI();

    private:
        inline static bool s_backendInitialized = false;

        void Init(const RenderTargetFormats &targets);
        void Shutdown();

        bool initialized_ = false;
        DrawCallback drawCallback_;
    };
} // namespace SF::Engine
