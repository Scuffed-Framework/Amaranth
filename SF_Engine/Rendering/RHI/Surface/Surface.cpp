#include <Platform/Windowing/WindowManager.hpp>
#include <Rendering/RHI/Surface/Surface.hpp>

namespace SF::Engine
{
    RHI::Expected<std::unique_ptr<Surface>> Surface::Create(RHI::Device &device, const Window &window,
                                                            const Config &config)
    {
        std::unique_ptr<Surface> self(new Surface(device, window));

        const Ui32Vec2 ext = window.GetSize();

        RHI::SwapchainDesc desc{};
        desc.nativeWindow  = GetNativeWindowHandle(window);
        desc.nativeDisplay = GetNativeDisplayHandle(window.GetCurrentMonitor()->GetMonitor(), window);
        desc.width         = ext.x;
        desc.height        = ext.y;
        desc.imageCount    = config.imageCount;
        desc.format        = config.format;
        desc.present       = config.present;
        desc.hdr           = config.hdr;

        auto sc = device.CreateSwapchain(desc);
        if (!sc)
            return std::unexpected(sc.error());

        self->swapchain = *sc;
        self->width     = ext.x;
        self->height    = ext.y;
        return self;
    }

    Surface::~Surface()
    {
        // Destroy is deferred by the device; no GPU wait needed here.
        if (swapchain)
            device.Destroy(swapchain);
    }

    RHI::Result Surface::Resize()
    {
        const Ui32Vec2 ext = window.GetSize();

        // Minimized: a 0x0 swapchain is invalid. Remember to resize once the window comes back.
        if (ext.x == 0 || ext.y == 0)
        {
            width = height = 0;
            needsResize    = true;
            return RHI::Result::Ok;
        }

        if (!needsResize && ext.x == width && ext.y == height)
            return RHI::Result::Ok;

        const RHI::Result r = device.ResizeSwapchain(swapchain, ext.x, ext.y);
        if (r == RHI::Result::Ok)
        {
            width       = ext.x;
            height      = ext.y;
            needsResize = false;
        }
        return r;
    }

    RHI::Result Surface::Acquire(RHI::SwapchainImage &out)
    {
        if (needsResize || IsMinimized())
        {
            if (const RHI::Result r = Resize(); r != RHI::Result::Ok)
                return r;
            if (IsMinimized())
                return RHI::Result::NotReady;
        }

        RHI::Result r = device.AcquireNextImage(swapchain, out);
        if (r == RHI::Result::SwapchainOutOfDate)
        {
            needsResize = true;
            if (r = Resize(); r != RHI::Result::Ok)
                return r;
            if (IsMinimized())
                return RHI::Result::NotReady;
            r = device.AcquireNextImage(swapchain, out);
        }
        return r;
    }

    RHI::Result Surface::Present()
    {
        const RHI::Result r = device.Present(swapchain);
        if (r == RHI::Result::SwapchainOutOfDate)
            needsResize = true;
        return r;
    }
} // namespace SF::Engine
