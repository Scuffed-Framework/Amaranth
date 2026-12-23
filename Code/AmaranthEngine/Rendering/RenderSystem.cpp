#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "RenderSystem.hpp"

#include <tracy/Tracy.hpp>

#include <Engine/Engine.hpp>
#include <Platform/Windowing/WindowManager.hpp>
#include <Rendering/Camera/Camera.hpp>

#include "Assets/Bitmaps/Bitmap.hpp"
#include "SharedFunctions.hpp"
#include "SharedSamplers.hpp"
#include "Visuals/Sky/Atmosphere/LUT/AtmoLUTs.hpp"

namespace Amaranth
{
    namespace
    {
        constexpr bool IsBgra(const RHI::ImageFormat f)
        {
            return f == RHI::ImageFormat::BGRA8Unorm || f == RHI::ImageFormat::BGRA8Srgb;
        }

        constexpr bool IsRgba8(const RHI::ImageFormat f)
        {
            return f == RHI::ImageFormat::RGBA8Unorm || f == RHI::ImageFormat::RGBA8Srgb;
        }
    } // namespace

    void RenderSystem::CreateDesc()
    {
        pipelineCachePath = (GetExecutablePath() / "PipelineCache.bin").string();

        RHI::Backend backend = RHI::Backend::Vulkan;
#if defined(_PLATFORM_WINDOWS) || defined(_PLATFORM_XBOX)
        backend = RHI::Backend::D3D12;
#endif

        // GPU-assisted validation instruments every shader and is the usual reason a frame costs 5-10x: it is opt-in.
        //   AMARANTH_GPU_VALIDATION=1      turn it on
        //   AMARANTH_FRAMES_IN_FLIGHT=N    1..3, default 3. 1 is a diagnostic: if a glitch (flicker, missing sky/SSR/
        //                                  clouds) goes away with 1, it is a frame-in-flight hazard, not a shader bug.
        const auto envFlag = [](const char *name, const bool fallback)
        {
            const char *v = std::getenv(name);
            return v ? (v[0] != '\0' && v[0] != '0') : fallback;
        };
        uint32_t frames = 3;
        if (const char *v = std::getenv("AMARANTH_FRAMES_IN_FLIGHT"))
            frames = std::clamp(static_cast<uint32_t>(std::strtoul(v, nullptr, 10)), 1u, 3u);

        deviceDesc = {
                .backend             = backend,
                .enableValidation    = envFlag("AMARANTH_GPU_VALIDATION", false),
                .enableGpuValidation = envFlag("AMARANTH_GPU_VALIDATION", false),
                .framesInFlight      = frames,
                .applicationName     = "Application", // Who cares if the app name here is the game name?
                .pipelineCachePath   = pipelineCachePath.c_str(),
        };
    }

    RenderSystem::RenderSystem() : fpsLimit(-1.0f)
    {
        CreateDesc();

        if (!RHI::IsBackendAvailable(deviceDesc.backend))
        {
            Log::Warning("RHI backend {} is not available in this build; falling back to Vulkan",
                         static_cast<int>(deviceDesc.backend));
            deviceDesc.backend = RHI::Backend::Vulkan;
        }

        auto created = RHI::CreateDevice(deviceDesc);
        if (!created)
            throw std::runtime_error(std::string("Failed to create the RHI device: ") + RHI::ToString(created.error()));
        device = std::move(*created);
        RHI::SetMainDevice(device.get());

        Log::Info("RHI device created: {}", device->GetAdapter().name);

        WindowManager::Get()->OnAddWindow().connect([this](Window *window, bool) { AddTarget(window); });

        Log::Info("RenderSystem fully initialized");
    }

    void RenderSystem::PostInit()
    {
        SharedSamplers::CreateSamplers();
        bindlessMgr = RHI::BindlessHeap::Create(*GetLogicalDevice()).value();
        CreateSharedCameraBuffer();
        AtmoLUTs::Init();
    }

    void RenderSystem::PreShutdown() const
    {
        if (shutdownDone)
            return;
        shutdownDone = true;

        if (bindlessMgr)
            bindlessMgr->FlushAllPendingFrees();
        DestroySharedCameraBuffer();
        AtmoLUTs::Shutdown();
        SharedSamplers::DestroySamplers();
    }

    RenderSystem::~RenderSystem()
    {
        if (device)
            device->WaitIdle();

        renderer = nullptr; // frees the graph, its images and every pass's pipelines
        PreShutdown();
        bindlessMgr.reset();

        for (const auto &pending: pendingCaptures)
            if (device)
                device->Destroy(pending.readback);
        pendingCaptures.clear();

        if (device)
        {
            for (auto &t: targets)
                if (t.swapchain)
                    device->Destroy(t.swapchain);
            targets.clear();
        }

        RHI::SetMainDevice(nullptr);
        device.reset();
    }

    void RenderSystem::AddTarget(Window *window)
    {
        const auto size = window->GetSize();

        RHI::SwapchainDesc desc;
        desc.nativeWindow = window->GetWindow();
        desc.width        = size.x;
        desc.height       = size.y;
        desc.imageCount   = 3;
        desc.format       = RHI::ImageFormat::BGRA8Unorm;
        desc.present      = RHI::PresentMode::VSync;

        auto swapchain = device->CreateSwapchain(desc);
        if (!swapchain)
        {
            Log::Error("Failed to create a swapchain for a window: {}", RHI::ToString(swapchain.error()));
            return;
        }

        Target t;
        t.window    = window;
        t.swapchain = *swapchain;
        t.format    = device->GetSwapchainFormat(*swapchain);
        t.extent    = {size.x, size.y};
        t.requested = t.extent;
        targets.push_back(t);
    }

    void RenderSystem::ResizeTargets()
    {
        for (auto &t: targets)
        {
            if (!t.window)
                continue;

            const auto size = t.window->GetSize();
            if (size.x == 0 || size.y == 0)
                continue; // minimised: nothing to resize to yet

            const UVec2 want{size.x, size.y};
            if (!t.resizePending && want == t.requested)
                continue;

            ZoneScopedNC("ResizeSwapchain", 0xFF4040);
            const RHI::Result r = device->ResizeSwapchain(t.swapchain, want.x, want.y);
            if (RHI::Failed(r) && r != RHI::Result::NotReady)
            {
                Log::Error("Swapchain resize to {}x{} failed: {}", want.x, want.y, RHI::ToString(r));
                continue;
            }

            t.requested     = want;
            t.resizePending = false;
            t.format        = device->GetSwapchainFormat(t.swapchain);
        }
    }

    static void UpdateSharedCameraData()
    {
        ZoneScopedN("UpdateSharedCameraData");
        const float raw_nano          = static_cast<float>(GetDeltaTime().count());
        SharedCameraData.screenHeight = static_cast<int>(GetScreenSize().y);
        SharedCameraData.screenWidth  = static_cast<int>(GetScreenSize().x);
        SharedCameraData.aspectRatio =
                static_cast<float>(SharedCameraData.screenWidth) / static_cast<float>(SharedCameraData.screenHeight);
        SharedCameraData.cameraPosition     = GetCameraPosition4();
        SharedCameraData.deltaTime          = static_cast<float>(Milliseconds(raw_nano / 1000000.0f).count());
        SharedCameraData.inverseProjection  = GetInvProjection();
        SharedCameraData.inverseView        = GetInvView();
        SharedCameraData.viewProjection     = GetProjection();
        SharedCameraData.prevViewProjection = GetPrevViewProjection(); // :)
        SharedCameraData.view               = GetView();
        GetSharedCameraBuffer().Update(SharedCameraData);
    }

    void RenderSystem::Update()
    {
        fps.Update(ClockNow());

        ZoneScopedN("RenderSystem::Update");
        const auto mainWindow = WindowManager::Get()->GetWindow(0);

        // Early return if window is closing, iconified, or invalid size
        if (!renderer || targets.empty() || !mainWindow || mainWindow->ShouldClose() || mainWindow->IsIconified())
            return;

        if (const auto windowSize = mainWindow->GetSize(); windowSize.x == 0 || windowSize.y == 0)
            return;

        ResizeTargets();

        FrameGraph &graph = renderer->GetFrameGraph();

        if (!renderer->IsStarted())
        {
            // Passes build their pipelines from the formats of the images they render to, so the graph has to know
            // the backbuffer format (and the size view-relative images are scaled from) before Start() declares them.
            graph.SetBackbufferFormat(targets[0].format);
            graph.SetViewExtent(targets[0].extent);
            renderer->Start();
            renderer->SetStarted(true);
        }

        {
            ZoneScopedN("renderer->Update");
            renderer->Update();
        }

        UpdateSharedCameraData();

        if (auto *bindless = GetBindlessHeap())
        {
            ZoneScopedN("Bindless::Tick");
            bindless->Tick();
        }

        if (const RHI::Result r = device->BeginFrame(); RHI::Failed(r))
        {
            if (r == RHI::Result::DeviceLost)
            {
                Log::Critical("[RenderSystem] Device lost in BeginFrame; exiting immediately.");
                std::exit(EXIT_FAILURE);
            }
            Log::Error("BeginFrame failed: {}", RHI::ToString(r));
            return;
        }

        for (size_t id = 0; id < targets.size(); ++id)
            RenderTarget(id);

        if (const RHI::Result r = device->EndFrame(); RHI::Failed(r))
            Log::Error("EndFrame failed: {}", RHI::ToString(r));

        FinishCaptures();
    }

    void RenderSystem::RenderTarget(const size_t id)
    {
        ZoneScopedN("RenderTarget");
        Target &t = targets[id];
        if (!t.swapchain)
            return;

        // ---- acquire. Out-of-date is routine during resizes; the image is simply not rendered this frame.
        RHI::SwapchainImage image;
        {
            ZoneScopedN("AcquireNextImage");
            const RHI::Result a = device->AcquireNextImage(t.swapchain, image);
            if (a == RHI::Result::SwapchainOutOfDate || a == RHI::Result::SwapchainSurfaceLost)
            {
                t.resizePending = true;
                return;
            }
            if (a == RHI::Result::DeviceLost)
            {
                Log::Critical("[RenderSystem] Device lost during AcquireNextImage; exiting immediately.");
                std::exit(EXIT_FAILURE);
            }
            if (RHI::Failed(a))
            {
                Log::Error("Failed to acquire a swapchain image: {}", RHI::ToString(a));
                return;
            }
        }

        // From here the image is acquired: it must be submitted and presented, even if something below fails.
        auto cmdResult = device->AcquireCommandList(RHI::QueueType::Graphics);
        if (!cmdResult)
        {
            Log::Error("Failed to acquire a command list: {}", RHI::ToString(cmdResult.error()));
            return;
        }
        RHI::CommandList &cmd = **cmdResult;

        if (const RHI::Result b = cmd.Begin(); RHI::Failed(b))
        {
            Log::Error("CommandList::Begin failed: {}", RHI::ToString(b));
            return;
        }

        if (const RHI::ImageDesc *desc = device->GetImageDesc(image.image))
            t.extent = {desc->extent.x, desc->extent.y};

        FrameGraph &graph = renderer->GetFrameGraph();
        if (id == 0)
        {
            graph.SetViewExtent(t.extent);
            ZoneScopedN("onRecordViewports");
            onRecordViewports.Broadcast(cmd, device->GetFrameSlot());
        }

        graph.SetBackbuffer(image, t.format, t.extent);
        {
            ZoneScopedN("FrameGraph::Execute");
            graph.Execute(cmd);
        }

        RecordCapture(cmd, id, image);

        cmd.End();

        {
            ZoneScopedN("Submit");
            RHI::CommandList *lists[] = {&cmd};
            RHI::SubmitInfo submit;
            submit.queue = RHI::QueueType::Graphics;
            submit.lists = lists;
            if (const RHI::Result s = device->Submit(submit); RHI::Failed(s))
            {
                if (s == RHI::Result::DeviceLost)
                {
                    Log::Critical("[RenderSystem] Device lost during Submit; exiting immediately.");
                    std::exit(EXIT_FAILURE);
                }
                Log::Error("Submit failed: {}", RHI::ToString(s));
            }
        }

        {
            ZoneScopedN("Present");
            const RHI::Result p = device->Present(t.swapchain);
            if (p == RHI::Result::SwapchainOutOfDate || p == RHI::Result::SwapchainSurfaceLost)
            {
                t.resizePending = true;
            } else if (p == RHI::Result::DeviceLost)
            {
                Log::Critical("[RenderSystem] Device lost during Present; exiting immediately.");
                std::exit(EXIT_FAILURE);
            } else if (RHI::Failed(p))
            {
                Log::Error("Failed to present the swapchain image: {}", RHI::ToString(p));
            }
        }
    }

    // Screenshots

    void RenderSystem::CaptureScreenshot(const std::filesystem::path &filename, const size_t surfaceId) const
    {
        captureRequests.push_back({filename, surfaceId});
    }

    void RenderSystem::RecordCapture(RHI::CommandList &cmd, const size_t id, const RHI::SwapchainImage &image)
    {
        const auto matches = [id](const CaptureRequest &r) { return r.surface == id; };
        if (std::ranges::none_of(captureRequests, matches))
            return;

        const Target &t = targets[id];
        if (!IsBgra(t.format) && !IsRgba8(t.format))
        {
            Log::Error("CaptureScreenshot: swapchain format {} is not supported for capture (8-bit RGBA/BGRA only)",
                       static_cast<int>(t.format));
            std::erase_if(captureRequests, matches);
            return;
        }

        const uint64_t bytes = static_cast<uint64_t>(t.extent.x) * t.extent.y * 4;

        RHI::BufferDesc bd;
        bd.size      = bytes;
        bd.usage     = RHI::BufferUsageFlags::TransferDst;
        bd.memory    = RHI::MemoryUsage::Readback;
        bd.debugName = "ScreenshotReadback";

        for (auto &req: captureRequests)
        {
            if (!matches(req))
                continue;

            auto buffer = device->CreateBuffer(bd);
            if (!buffer)
            {
                Log::Error("CaptureScreenshot: readback buffer creation failed: {}", RHI::ToString(buffer.error()));
                continue;
            }

            // The graph leaves the backbuffer in Present; borrow it for the copy and give it back.
            RHI::ImageBarrier toCopy;
            toCopy.image  = image.image;
            toCopy.before = RHI::ResourceState::Present;
            toCopy.after  = RHI::ResourceState::CopySource;
            cmd.Barrier(std::span(&toCopy, 1));

            RHI::BufferImageCopy region;
            region.imageExtent = {t.extent.x, t.extent.y, 1};
            cmd.CopyImageToBuffer(image.image, *buffer, std::span(&region, 1));

            RHI::ImageBarrier toPresent;
            toPresent.image  = image.image;
            toPresent.before = RHI::ResourceState::CopySource;
            toPresent.after  = RHI::ResourceState::Present;
            cmd.Barrier(std::span(&toPresent, 1));

            pendingCaptures.push_back({req.path, *buffer, t.extent, t.format});
        }

        std::erase_if(captureRequests, matches);
    }

    void RenderSystem::FinishCaptures()
    {
        if (pendingCaptures.empty())
            return;

        device->WaitQueueIdle(RHI::QueueType::Graphics); // the copy was in the frame we just submitted

        for (const auto &pending: pendingCaptures)
        {
            const size_t bytes = static_cast<size_t>(pending.extent.x) * pending.extent.y * 4;
            auto data          = std::make_unique<uint8_t[]>(bytes);

            const RHI::Result r = device->ReadbackBuffer(
                    pending.readback, 0, std::span<std::byte>(reinterpret_cast<std::byte *>(data.get()), bytes));
            device->Destroy(pending.readback);
            if (RHI::Failed(r))
            {
                Log::Error("CaptureScreenshot: readback failed: {}", RHI::ToString(r));
                continue;
            }

            if (IsBgra(pending.format)) // Bitmap writers expect RGBA
                for (size_t i = 0; i < bytes; i += 4)
                    std::swap(data[i], data[i + 2]);

            const RHI::ImageFormat out =
                    pending.format == RHI::ImageFormat::BGRA8Srgb || pending.format == RHI::ImageFormat::RGBA8Srgb
                            ? RHI::ImageFormat::RGBA8Srgb
                            : RHI::ImageFormat::RGBA8Unorm;
            Bitmap bitmap(std::move(data), Ui32Vec3{pending.extent.x, pending.extent.y, 1}, out);
            File path(std::filesystem::path("Screenshot-" + GetDateTime()));
            bitmap.Write(path);
        }

        pendingCaptures.clear();
    }
} // namespace Amaranth
