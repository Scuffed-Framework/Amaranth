#pragma once
#include <cstdint>
#include <memory>

#include <Rendering/RHI/Device.hpp>

namespace SF::Engine
{
    class Window;

    /// Presentation target for a Window. Owns the RHI swapchain; the backend creates and owns the native
    /// surface (VkSurfaceKHR / DXGI) internally, so none of that is exposed here.
    class Surface
    {
    public:
        struct Config
        {
            RHI::PresentMode present = RHI::PresentMode::Immediate;
            RHI::ImageFormat format  = RHI::ImageFormat::BGRA8Unorm; // backend falls back if unsupported
            uint32_t imageCount      = 3;
            bool hdr                 = false; // honored only if the surface reports HDR support
        };

        [[nodiscard]] static RHI::Expected<std::unique_ptr<Surface>>
        Create(RHI::Device &device, const Window &window,
               const Config &config = {RHI::PresentMode::Immediate, RHI::ImageFormat::BGRA8Unorm, 3, false});
        ~Surface();

        Surface(const Surface &)            = delete;
        Surface &operator=(const Surface &) = delete;
        Surface(Surface &&)                 = delete;
        Surface &operator=(Surface &&)      = delete;

        [[nodiscard]] RHI::RhiSwapchain GetSwapchain() const { return swapchain; }
        [[nodiscard]] RHI::ImageFormat GetFormat() const { return device.GetSwapchainFormat(swapchain); }
        [[nodiscard]] bool IsHdr() const { return device.IsSwapchainHdr(swapchain); }
        [[nodiscard]] uint32_t GetWidth() const { return width; }
        [[nodiscard]] uint32_t GetHeight() const { return height; }
        [[nodiscard]] bool IsMinimized() const { return width == 0 || height == 0; }

        /// Resizes to the window's current framebuffer size. No-op while minimized (0x0) or if unchanged.
        RHI::Result Resize();

        /// Acquires the next image. On SwapchainOutOfDate it resizes to the current window size and retries once.
        /// Returns NotReady while minimized; skip the frame in that case.
        RHI::Result Acquire(RHI::SwapchainImage &out);

        /// Presents the frame. SwapchainOutOfDate is not fatal: the next Acquire() recovers.
        RHI::Result Present();

    private:
        Surface(RHI::Device &device, const Window &window) : device(device), window(window) {}

        RHI::Device &device;
        const Window &window;

        RHI::RhiSwapchain swapchain{};
        uint32_t width = 0, height = 0;
        bool needsResize = false;
    };
} // namespace SF::Engine
