#pragma once

#include <Communication/Delegates/MultiCastDelegate.hpp>
#include <Engine/Module.hpp>
#include <Platform/Windowing/WindowManager.hpp>

#include "RHI/BindlessHeap.hpp"
#include "RHI/Device.hpp"
#include "Renderer.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace Amaranth
{
    // TODO: hook into EBUS and see if we are going into background, if so, stop rendering
    /**
     * @brief Module that owns the RHI device, one swapchain per window, and drives the frame graph.
     *
     * A frame is: Device::BeginFrame -> per window: acquire the swapchain image, record
     * `FrameGraph::Execute()` with that image as the graph's backbuffer, submit, present -> Device::EndFrame.
     * There are no render stages, semaphores or per-surface fences here; frame pacing, command pools and
     * swapchain synchronisation live inside the RHI.
     */
    class RenderSystem final : public ModuleRegistrar<RenderSystem>
    {
        friend class ModuleRegistrar<RenderSystem>;
        REGISTER_MODULE_EX(RenderSystem, ModuleStage::Render, ModuleStartupStage::PreEngineInitComplete,
                           Requires<WindowManager>{});

    public:
        RenderSystem();
        ~RenderSystem() override;

        void PostInit();
        void PreShutdown() const;

        // Module interface implementation
        void Update() override;

        ModuleStage GetStage() const override { return ModuleStage::Render; }
        TypeId GetTypeId() const override { return TypeInfo<Module>::GetTypeId<RenderSystem>(); }
        std::string_view GetName() const override { return "RenderSystem"; }

        /**
         * @brief Saves the swapchain image of `surfaceId` as of the next rendered frame.
         * The capture is recorded into that frame and written once it has completed.
         */
        void CaptureScreenshot(const std::filesystem::path &filename, size_t surfaceId = 0) const;

        // ---- device
        [[nodiscard]] RHI::Device &GetDevice() const noexcept { return *device; }
        [[nodiscard]] RHI::Device *GetLogicalDevice() const noexcept { return device.get(); }

        // ---- windows / swapchains
        [[nodiscard]] size_t GetSurfaceCount() const noexcept { return targets.size(); }

        [[nodiscard]] RHI::RhiSwapchain GetSwapchain(const size_t id) const noexcept
        {
            return id < targets.size() ? targets[id].swapchain : RHI::RhiSwapchain{};
        }

        [[nodiscard]] RHI::ImageFormat GetSwapchainFormat(const size_t id) const noexcept
        {
            return id < targets.size() ? targets[id].format : RHI::ImageFormat::Undefined;
        }

        /// Size of the swapchain images of surface `id` as of the last rendered frame.
        [[nodiscard]] UVec2 GetSwapchainExtent(const size_t id) const noexcept
        {
            return id < targets.size() ? targets[id].extent : UVec2{0, 0};
        }

        /// Flags a surface for a swapchain resize at the start of the next frame.
        void SetFramebufferResized(const size_t id)
        {
            if (id < targets.size())
                targets[id].resizePending = true;
        }

        // ---- renderer
        void SetRenderer(std::unique_ptr<Renderer> &&r) { renderer = std::move(r); }
        [[nodiscard]] Renderer *GetRenderer() const noexcept { return renderer.get(); }

        RHI::BindlessHeap *GetBindlessHeap() const { return bindlessMgr.get(); }

        MulticastDelegate<RHI::CommandList &, size_t> &OnRecordViewports() { return onRecordViewports; }

    private:
        struct Target
        {
            Window *window = nullptr;
            RHI::RhiSwapchain swapchain{};
            RHI::ImageFormat format = RHI::ImageFormat::Undefined;
            UVec2 extent{0, 0};
            UVec2 requested{0, 0}; // last size asked of the swapchain (the real extent can differ, e.g. HiDPI clamping)
            bool resizePending = false;
        };

        struct CaptureRequest
        {
            std::filesystem::path path;
            size_t surface = 0;
        };

        void CreateDesc();
        void AddTarget(Window *window);
        void ResizeTargets();
        void RenderTarget(size_t id);
        void RecordCapture(RHI::CommandList &cmd, size_t id, const RHI::SwapchainImage &image);
        void FinishCaptures();

        RHI::DeviceDesc deviceDesc;
        std::string pipelineCachePath;
        std::unique_ptr<RHI::Device> device;

        std::vector<Target> targets;
        std::unique_ptr<Renderer> renderer;
        std::unique_ptr<RHI::BindlessHeap> bindlessMgr;

        // Screenshots: requested -> recorded into a frame (readback buffer) -> written after the frame completed.
        struct PendingCapture
        {
            std::filesystem::path path;
            RHI::RhiBuffer readback{};
            UVec2 extent{0, 0};
            RHI::ImageFormat format = RHI::ImageFormat::Undefined;
        };
        mutable std::vector<CaptureRequest> captureRequests;
        std::vector<PendingCapture> pendingCaptures;

        mutable bool shutdownDone = false;

        MulticastDelegate<RHI::CommandList &, size_t> onRecordViewports;

        float fpsLimit;
        UpdateClock<> fps;

    public:
        /**
         * Gets the fps limit.
         * @return The frame per second limit.
         */
        [[nodiscard]] float GetFpsLimit() const { return fpsLimit; }

        /**
         * Sets the fps limit. -1 disables limits.
         * @param limit The new frame per second limit.
         */
        void SetFpsLimit(const float limit) { this->fpsLimit = limit; }

        /**
         * Gets the average FPS over a short interval.
         * @return The frames per second.
         */
        [[nodiscard]] uint32_t GetFps() const { return fps.value_; }
    };
} // namespace Amaranth
