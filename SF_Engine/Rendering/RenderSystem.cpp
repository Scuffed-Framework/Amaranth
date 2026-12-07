#define VMA_DEBUG_LOG
#include <string>
#include <vector>

#include "RenderSystem.hpp"

#include <cstring>

#include <Platform/Windowing/WindowManager.hpp>
#include <tracy/Tracy.hpp>
#include "SharedSamplers.hpp"

#include <Rendering/Camera/Camera.hpp>
#include "SharedFunctions.hpp"
#include "Visuals/Sky/Atmosphere/LUT/AtmoLUTs.hpp"

namespace SF::Engine
{
    RenderSystem::RenderSystem() :
        instance(std::make_unique<Instance>()), physicalDevice(std::make_unique<PhysicalDevice>(*instance)),
        logicalDevice(std::make_unique<LogicalDevice>(*instance, *physicalDevice)), elapsedPurge(5s)
    {
        WindowManager::Get()->OnAddWindow().connect(
                [this](Window *window, bool)
                {
                    surfaces.emplace_back(
                            std::make_unique<Surface>(*instance, *physicalDevice, *logicalDevice, *window));
                });

        VmaAllocatorCreateInfo allocatorCreateInfo = {};
        allocatorCreateInfo.vulkanApiVersion       = VK_API_VERSION_1_2;
        allocatorCreateInfo.physicalDevice         = &*physicalDevice->GetPhysicalDevice();
        allocatorCreateInfo.device                 = *logicalDevice;
        allocatorCreateInfo.instance               = *instance;

        VmaVulkanFunctions vmaVulkanFunctions    = {};
        vmaVulkanFunctions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
        vmaVulkanFunctions.vkGetDeviceProcAddr   = vkGetDeviceProcAddr;
        allocatorCreateInfo.pVulkanFunctions     = &vmaVulkanFunctions;

        Log::Info("Creating VMA allocator");
        if (const VkResult vmaResult = vmaCreateAllocator(&allocatorCreateInfo, &alloc); vmaResult != VK_SUCCESS)
            throw std::runtime_error("Failed to create VMA allocator: " + StrVkResult(vmaResult));
        Log::Info("VMA allocator created");

        CreatePipelineCache();
        Log::Info("Pipeline cache created");
        Log::Info("RenderSystem fully initialized");
    }

    void RenderSystem::PostInit()
    {
        SharedSamplers::CreateSamplers();
        bindlessMgr = std::make_unique<BindlessManager>();
        config      = std::make_unique<SMARTRenderSystemConfig>();
        CreateSharedCameraBuffer();
        AtmoLUTs::Init();
    }

    void RenderSystem::PreShutdown() const
    {
        if (bindlessMgr)
            bindlessMgr->FlushAllPendingFrees();
        DestroySharedCameraBuffer();
        AtmoLUTs::Shutdown();
        SharedSamplers::DestroySamplers();
    }

    RenderSystem::~RenderSystem()
    {
        if (logicalDevice && *logicalDevice != VK_NULL_HANDLE)
        {
            if (const VkResult res = vkDeviceWaitIdle(*logicalDevice); res == VK_ERROR_DEVICE_LOST)
            {
                Log::Critical("[RenderSystem] Device was lost prior to shutdown; exiting immediately, no cleanup.");
                _Exit(EXIT_FAILURE);
            }
        }

        renderer = nullptr;
        swapchains.clear();
        PreShutdown();
        vkDestroyPipelineCache(*logicalDevice, pipelineCache, nullptr);
        vmaDestroyAllocator(alloc);
        computeCommandPool.reset();
        commandPools.clear();
        for (const auto &perSurfaceBuffer: perSurfaceBuffers)
        {
            for (size_t i = 0; i < perSurfaceBuffer->flightFences.size(); i++)
            {
                vkDestroyFence(*logicalDevice, perSurfaceBuffer->flightFences[i], nullptr);
                vkDestroySemaphore(*logicalDevice, perSurfaceBuffer->renderCompletes[i], nullptr);
                vkDestroySemaphore(*logicalDevice, perSurfaceBuffer->presentCompletes[i], nullptr);
            }
            perSurfaceBuffer->commandBuffers.clear();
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
        ZoneScopedN("RenderSystem::Update");
        const auto mainWindow = WindowManager::Get()->GetWindow(0);

        // Early return if window is closing, iconified, or invalid size
        if (!renderer || !mainWindow || mainWindow->ShouldClose() || mainWindow->IsIconified())
            return;

        if (const auto windowSize = mainWindow->GetSize(); windowSize.x == 0 || windowSize.y == 0)
            return;

        if (!renderer->started)
        {
            ResetRenderStages();
            renderer->Start();
            renderer->started = true;
        }

        {
            ZoneScopedN("renderer->Update");
            renderer->Update();
        }

        UpdateSharedCameraData();

        if (auto *bindless = GetBindlessManager())
        {
            ZoneScopedN("Bindless::Tick");
            bindless->Tick();
        }

        {
            ZoneScopedN("RenderStages Update");
            for (const auto &renderStage: renderer->renderStages)
                renderStage->Update();
        }

        bool anyOutOfDate = false;
        for (const auto &renderStage: renderer->renderStages)
        {
            if (renderStage->IsOutOfDate())
            {
                anyOutOfDate = true;
                break;
            }
        }

        if (anyOutOfDate)
        {
            ZoneScopedNC("RecreatePass (out of date)", 0xFF4040);
            // Rebuild ALL stages (and the swapchain if needed) for the new window size, then fall
            // through and render + present THIS frame at the new size. Previously this returned
            // without presenting, so during an interactive resize (a rebuild nearly every Update)
            // no frame was ever presented and the compositor kept showing the stale old-size image
            // with an uncovered black / garbage border where the window had grown.
            RecreatePass();
        }

        for (auto [id, swapchain]: Enumerate(swapchains))
        {
            const auto &perSurfaceBuffer = perSurfaceBuffers[id];

            // NOTE: removed the standalone vkWaitForFences(..., UINT64_MAX) that used to
            // sit here. AcquireNextImage() already waits on this exact fence internally,
            // with a bounded 1s timeout that converts a timeout into VK_ERROR_OUT_OF_DATE_KHR.
            // The UINT64_MAX wait here had no such escape hatch: if the fence's paired
            // Submit() was ever skipped (see the StartRenderpass failure case below,
            // pre-fix), this call would hang forever with the window fully frozen.
            VkResult acquireResult;
            {
                ZoneScopedN("AcquireNextImage");
                acquireResult =
                        swapchain->AcquireNextImage(perSurfaceBuffer->presentCompletes[perSurfaceBuffer->currentFrame],
                                                    perSurfaceBuffer->flightFences[perSurfaceBuffer->currentFrame]);
            }

            static int s_consecutiveTimeouts = 0;
            if (acquireResult == VK_TIMEOUT)
            {
                // The in-flight fence didn't signal within the bounded wait: presentation/GPU is
                // stalled (e.g. compositor holding frames during an interactive resize). This is
                // NOT an out-of-date swapchain; recreating here destroys sync objects still in
                // flight. Skip this frame and try again. Only if it stays stuck (a skipped Submit
                // leaves the fence unsignaled forever) fall back to a full recreate.
                if (++s_consecutiveTimeouts < 8)
                    return;
                Log::Warning("[RenderSystem] Frame fence timed out {} times in a row; recreating swapchain.",
                             s_consecutiveTimeouts);
                s_consecutiveTimeouts = 0;
                RecreateSwapchain();
                return;
            }
            s_consecutiveTimeouts = 0;

            if (acquireResult == VK_ERROR_OUT_OF_DATE_KHR)
            {
                RecreateSwapchain();
                return;
            }

            if (acquireResult == VK_ERROR_DEVICE_LOST)
            {
                Log::Critical("[RenderSystem] VK_ERROR_DEVICE_LOST during AcquireNextImage; exiting immediately.");
                std::exit(EXIT_FAILURE);
            }

            if (acquireResult == VK_SUBOPTIMAL_KHR)
            {
                perSurfaceBuffer->framebufferResized = true;
            } else if (acquireResult != VK_SUCCESS)
            {
                Log::Error("Failed to acquire swap chain image!\n");
                return;
            }

            Pipeline::Stage stage;
            bool wentStale = false;

            if (id == 0) // async compute is per-frame state of the primary surface
                renderer->GetFrameGraph().AsyncBeginFrame(perSurfaceBuffer->currentFrame, swapchain->GetImageCount());

            for (auto &renderStage: renderer->renderStages)
            {
                ZoneScopedN("RenderStage record");
                ZoneValue(static_cast<uint64_t>(stage.first));
                auto &commandBuffer = perSurfaceBuffer->commandBuffers[perSurfaceBuffer->currentFrame];

                if (!commandBuffer->IsRunning())
                    commandBuffer->Begin(VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT);

                if (id == 0) // once per frame, not once per surface
                {
                    ZoneScopedN("onRecordViewports");
                    onRecordViewports.Broadcast(*commandBuffer.get(), perSurfaceBuffer->currentFrame);
                }

                // Async compute: close a fork whose first consumer lives in this stage, then (below)
                // open this stage's own. Joins come before the entry barriers so those run on the
                // graphics queue with ownership back where it belongs.
                if (id == 0)
                {
                    ZoneScopedN("FrameGraph.AsyncJoinAtStageEntry");
                    renderer->GetFrameGraph().AsyncJoinAtStageEntry(stage.first, *commandBuffer);
                }

                // Layout transitions for graph-owned transient textures this stage uses. Must precede
                // every PreRender() of the stage (compute passes read/write them in their planned layout).
                {
                    ZoneScopedN("FrameGraph.EmitStageEntryBarriers");
                    renderer->GetFrameGraph().EmitStageEntryBarriers(stage.first, *commandBuffer);
                }

                if (id == 0)
                {
                    ZoneScopedN("FrameGraph.AsyncFork");
                    renderer->GetFrameGraph().AsyncFork(stage.first, *commandBuffer);
                }

                {
                    ZoneScopedN("PassManager.PreRenderStage");
                    for (const auto &subpass: renderStage->GetSubpasses())
                    {
                        stage.second = subpass.GetBinding();
                        renderer->PassManager.PreRenderStage(stage, *commandBuffer);
                    }
                }
                stage.second = 0;

                // A fork whose planned consumer never ran its PreRender (disabled pass) still has to
                // be closed before this stage's render scope begins.
                if (id == 0)
                    renderer->GetFrameGraph().AsyncEndOfSweep(stage.first, *commandBuffer);

                // Frame-graph-driven resource barriers: this is the only point guaranteed to run
                // after every PreRender() for this render stage (compute dispatches, etc.) and
                // before its renderpass and therefore its attachments' LOAD_OP_CLEAR
                // begins. Barriers can't be recorded once vkCmdBeginRenderPass has run, so this
                // has to happen here, not inside any individual pass. A no-op for any render
                // stage with no passes registered in the frame graph.
                {
                    ZoneScopedN("FrameGraph.EmitPendingBarriers");
                    renderer->GetFrameGraph().EmitPendingBarriers(stage.first, *commandBuffer);
                }

                if (!StartRenderpass(id, *renderStage))
                {
                    wentStale = true;
                    break;
                }

                {
                    ZoneScopedN("PassManager.RenderStage");
                    const auto &subpassList = renderStage->GetSubpasses();
                    for (uint32_t spIndex = 0; spIndex < subpassList.size(); ++spIndex)
                    {
                        stage.second = subpassList[spIndex].GetBinding();
                        renderStage->BeginSubpass(*commandBuffer, *swapchain, spIndex);
                        renderer->PassManager.RenderStage(stage, *commandBuffer);
                        renderStage->EndSubpass(*commandBuffer, spIndex);
                    }
                }

                EndRenderpass(id, *renderStage);
                stage.first++;
            }

            if (wentStale)
            {
                perSurfaceBuffer->framebufferResized = true;
                RecreatePass();
                return;
            }
        }

        if (elapsedPurge.GetElapsed() != 0)
        {
            for (auto it = commandPools.begin(); it != commandPools.end();)
            {
                if (it->second.use_count() <= 1)
                {
                    it = commandPools.erase(it);
                    continue;
                }
                ++it;
            }
        }
    }

    std::string RenderSystem::StrVkResult(const VkResult result)
    {
        return std::string(Reflection::enum_name<VkResult>(result));
    }

    void RenderSystem::CheckVkResult(const VkResult result)
    {
        if (result >= 0)
            return;
        if (result == VK_ERROR_DEVICE_LOST)
        {
            Log::Critical("[RenderSystem] VK_ERROR_DEVICE_LOST detected; exiting immediately, no cleanup.");
            _Exit(EXIT_FAILURE);
        }

        throw std::runtime_error("Vulkan error: " + StrVkResult(result));
    }

    void RenderSystem::CaptureScreenshot(const std::filesystem::path &filename, const size_t surfaceId) const
    {
        auto size = WindowManager::Get()->GetWindow(0)->GetSize();

        VkImage dstImage;
        VmaAllocation dstImageMemory;

        Image::CopyImage(swapchains[surfaceId]->GetActiveImage(), dstImage, dstImageMemory,
                         surfaces[surfaceId]->GetFormat().format, {size.x, size.y, 1}, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                         0, 0);

        VkImageSubresource imageSubresource{};
        imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;

        VkSubresourceLayout dstSubresourceLayout{};
        vkGetImageSubresourceLayout(*logicalDevice, dstImage, &imageSubresource, &dstSubresourceLayout);

        Bitmap bitmap(std::make_unique<uint8_t[]>(dstSubresourceLayout.size), size);

        void *data = nullptr;
        vmaMapMemory(alloc, dstImageMemory, &data);

        memcpy(bitmap.GetData().get(), static_cast<uint8_t *>(data) + dstSubresourceLayout.offset,
               static_cast<size_t>(dstSubresourceLayout.size));

        vmaUnmapMemory(alloc, dstImageMemory);
        vmaDestroyImage(alloc, dstImage, dstImageMemory);
        bitmap.Write(filename);
    }

    const RhiRenderStage *RenderSystem::GetRenderStage(const uint32_t index) const
    {
        if (renderer)
            return renderer->GetRenderStage(index);
        return nullptr;
    }

    const Descriptor *RenderSystem::GetAttachment(const std::string &name) const
    {
        if (const auto it = attachments.find(name); it != attachments.end())
            return it->second;
        return nullptr;
    }

    const std::shared_ptr<CommandPool> &RenderSystem::GetCommandPool(const std::thread::id &threadId)
    {
        if (const auto it = commandPools.find(threadId); it != commandPools.end())
            return it->second;
        return commandPools.emplace(threadId, make_shared<CommandPool>(threadId)).first->second;
    }

    const std::shared_ptr<CommandPool> &RenderSystem::GetComputeCommandPool()
    {
        if (!computeCommandPool)
            computeCommandPool =
                    std::make_shared<CommandPool>(std::this_thread::get_id(), logicalDevice->GetComputeFamily());
        return computeCommandPool;
    }

    void RenderSystem::CreatePipelineCache()
    {
        VkPipelineCacheCreateInfo pipelineCacheCreateInfo = {};
        pipelineCacheCreateInfo.sType                     = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
        CheckVkResult(vkCreatePipelineCache(*logicalDevice, &pipelineCacheCreateInfo, nullptr, &pipelineCache));
    }

    void RenderSystem::ResetRenderStages()
    {
        // Update render stages first so extents are populated from the window size
        for (const auto &renderStage: renderer->renderStages)
            renderStage->Update();

        RecreateSwapchain();

        for (const auto [id, swapchain]: Enumerate(swapchains))
        {
            if (const auto &perSurfaceBuffer = perSurfaceBuffers[id];
                perSurfaceBuffer->flightFences.size() != swapchain->GetImageCount())
                RecreateCommandBuffers(id);

            for (const auto &renderStage: renderer->renderStages)
                renderStage->Rebuild(*swapchain);
        }

        RecreateAttachmentsMap();
    }

    void RenderSystem::RecreateSwapchain()
    {
        ZoneScopedNC("RecreateSwapchain", 0xFF4040);
        const auto window = WindowManager::Get()->GetWindow(0);
        while (!window->ShouldClose() && (window->GetSize().x == 0 || window->GetSize().y == 0))
            WindowManager::Get()->WaitEvents();

        if (window->ShouldClose())
            return;

        CheckVkResult(vkDeviceWaitIdle(*logicalDevice));

        VkExtent2D displayExtent = {.width  = WindowManager::Get()->GetWindow(0)->GetSize().x,
                                    .height = WindowManager::Get()->GetWindow(0)->GetSize().y};
        swapchains.resize(surfaces.size());
        perSurfaceBuffers.resize(surfaces.size());
        for (const auto [id, surface]: Enumerate(surfaces))
        {
            swapchains[id] = std::make_unique<RhiSwapchain>(*physicalDevice, *surface, *logicalDevice, displayExtent,
                                                            swapchains[id].get());

            // Explicitly destroy semaphores and fences before replacing the buffer set.
            // Simply assigning a new PerSurfaceBuffers leaks them because the Vulkan
            // handles are plain VkSemaphore/VkFence values with no RAII wrappers.
            if (perSurfaceBuffers[id])
            {
                auto &psb = *perSurfaceBuffers[id];
                for (size_t i = 0; i < psb.flightFences.size(); i++)
                {
                    vkDestroyFence(*logicalDevice, psb.flightFences[i], nullptr);
                    vkDestroySemaphore(*logicalDevice, psb.renderCompletes[i], nullptr);
                    vkDestroySemaphore(*logicalDevice, psb.presentCompletes[i], nullptr);
                }
                psb.flightFences.clear();
                psb.renderCompletes.clear();
                psb.presentCompletes.clear();
                psb.commandBuffers.clear();
            }

            perSurfaceBuffers[id] = std::make_unique<PerSurfaceBuffers>();
            RecreateCommandBuffers(id);
        }

        CheckVkResult(vkDeviceWaitIdle(*logicalDevice));
    }

    void RenderSystem::RecreateCommandBuffers(const size_t surfaceId) const
    {
        auto &swapchain        = swapchains[surfaceId];
        auto &perSurfaceBuffer = perSurfaceBuffers[surfaceId];

        for (size_t i = 0; i < perSurfaceBuffer->flightFences.size(); i++)
        {
            vkDestroyFence(*logicalDevice, perSurfaceBuffer->flightFences[i], nullptr);
            vkDestroySemaphore(*logicalDevice, perSurfaceBuffer->renderCompletes[i], nullptr);
            vkDestroySemaphore(*logicalDevice, perSurfaceBuffer->presentCompletes[i], nullptr);
        }

        perSurfaceBuffer->presentCompletes.resize(swapchain->GetImageCount());
        perSurfaceBuffer->renderCompletes.resize(swapchain->GetImageCount());
        perSurfaceBuffer->flightFences.resize(swapchain->GetImageCount());
        perSurfaceBuffer->commandBuffers.resize(swapchain->GetImageCount());

        VkSemaphoreCreateInfo semaphoreCreateInfo = {};
        semaphoreCreateInfo.sType                 = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

        VkFenceCreateInfo fenceCreateInfo = {};
        fenceCreateInfo.sType             = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fenceCreateInfo.flags             = VK_FENCE_CREATE_SIGNALED_BIT;

        for (size_t i = 0; i < perSurfaceBuffer->flightFences.size(); i++)
        {
            CheckVkResult(vkCreateSemaphore(*logicalDevice, &semaphoreCreateInfo, nullptr,
                                            &perSurfaceBuffer->presentCompletes[i]));
            CheckVkResult(vkCreateSemaphore(*logicalDevice, &semaphoreCreateInfo, nullptr,
                                            &perSurfaceBuffer->renderCompletes[i]));
            CheckVkResult(vkCreateFence(*logicalDevice, &fenceCreateInfo, nullptr, &perSurfaceBuffer->flightFences[i]));
            perSurfaceBuffer->commandBuffers[i] = std::make_unique<CommandBuffer>(false);
        }
    }

    void RenderSystem::RecreatePass()
    {
        ZoneScopedNC("RecreatePass", 0xFF4040);
        const VkExtent2D displayExtent = {.width  = WindowManager::Get()->GetWindow(0)->GetSize().x,
                                          .height = WindowManager::Get()->GetWindow(0)->GetSize().y};

        CheckVkResult(vkQueueWaitIdle(logicalDevice->GetGraphicsQueue()));

        bool needsSwapchainRecreate = false;
        for (const auto [sid, swapchain]: Enumerate(swapchains))
        {
            const auto &psb = perSurfaceBuffers[sid];
            // Check ALL stages for a swapchain attachment, not just the one
            // passed in; RecreatePass may be invoked with any stage as the
            // trigger, and that stage might not be the one that owns swapchain.
            const bool anyStageHasSwapchain =
                    std::ranges::any_of(renderer->renderStages, [](const auto &rs) { return rs->HasSwapchain(); });

            if (anyStageHasSwapchain && (psb->framebufferResized || !swapchain->IsSameExtent(displayExtent)))
            {
                needsSwapchainRecreate = true;
            }
        }

        if (needsSwapchainRecreate)
            RecreateSwapchain();

        for (const auto [sid, swapchain]: Enumerate(swapchains))
        {
            if (perSurfaceBuffers[sid]->flightFences.size() != swapchain->GetImageCount())
                RecreateCommandBuffers(sid);

            for (const auto &stage: renderer->renderStages)
                stage->Rebuild(*swapchain);
        }

        RecreateAttachmentsMap();
    }

    void RenderSystem::RecreateAttachmentsMap()
    {
        ++attachmentGeneration;
        attachments.clear();

        for (const auto &renderStage: renderer->renderStages)
            attachments.insert(renderStage->descriptors.begin(), renderStage->descriptors.end());
    }

    bool RenderSystem::StartRenderpass(const size_t surfaceId, const RhiRenderStage &renderStage) const
    {
        ZoneScopedN("StartRenderpass");
        // Staleness is now handled up-front in Update(), so this should never
        // be true here. Kept as a safety net only; no RecreatePass call,
        // since calling it mid-loop is what caused the resize deadlock.
        if (renderStage.IsOutOfDate())
            return false;

        auto &swapchain           = swapchains[surfaceId];
        auto &perSurfaceBuffer    = perSurfaceBuffers[surfaceId];
        const auto &commandBuffer = perSurfaceBuffer->commandBuffers[perSurfaceBuffer->currentFrame];

        if (!commandBuffer->IsRunning())
            commandBuffer->Begin(VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT);

        // Use the stage's own framebuffer extent (clamped to the swapchain for swapchain stages),
        // NOT the raw swapchain extent: non-swapchain stages' attachments are sized from the
        // window, and a render area/viewport larger than the framebuffer is UB (GPU hang).
        const UVec2 stageExtent   = renderStage.GetEffectiveExtent(*swapchain);
        const VkExtent2D scExtent = {.width = stageExtent.x, .height = stageExtent.y};
        VkRect2D renderArea       = {};
        renderArea.offset         = {.x = 0, .y = 0};
        renderArea.extent         = scExtent;

        VkViewport viewport = {};
        viewport.x          = 0.0f;
        viewport.y          = 0.0f;
        viewport.width      = static_cast<float>(scExtent.width);
        viewport.height     = static_cast<float>(scExtent.height);
        viewport.minDepth   = 0.0f;
        viewport.maxDepth   = 1.0f;
        // Viewport/scissor are dynamic state and persist across the vkCmdBeginRendering scopes of
        // this stage's subpasses, same as they did across vkCmdNextSubpass.
        vkCmdSetViewport(*commandBuffer, 0, 1, &viewport);

        VkRect2D scissor = {};
        scissor.offset   = renderArea.offset;
        scissor.extent   = renderArea.extent;
        vkCmdSetScissor(*commandBuffer, 0, 1, &scissor);

        // Attachment layout transitions (UNDEFINED -> *_ATTACHMENT_OPTIMAL). The actual
        // vkCmdBeginRendering happens per subpass in Update().
        renderStage.BeginStage(*commandBuffer, *swapchain);

        return true;
    }

    void RenderSystem::EndRenderpass(const size_t surfaceId, const RhiRenderStage &renderStage) const
    {
        ZoneScopedN("EndRenderpass");
        const auto presentQueue      = logicalDevice->GetPresentQueue();
        const auto &swapchain        = swapchains[surfaceId];
        const auto &perSurfaceBuffer = perSurfaceBuffers[surfaceId];
        const auto &commandBuffer    = perSurfaceBuffer->commandBuffers[perSurfaceBuffer->currentFrame];

        // Last subpass already ended its rendering scope; transition attachments to their
        // resting layouts (SHADER_READ_ONLY / DEPTH_STENCIL_READ_ONLY / PRESENT_SRC).
        renderStage.EndStage(*commandBuffer, *swapchain);

        if (!renderStage.HasSwapchain())
            return;

        // Last stage of the frame: no async work may still be in flight past the final submission.
        if (surfaceId == 0)
            renderer->GetFrameGraph().AsyncFinish(*commandBuffer);

        const uint32_t imageIndex = swapchain->GetActiveImageIndex();

        {
            ZoneScopedN("CommandBuffer End+Submit");
            commandBuffer->End();
            // vkQueueSubmit2 path: also carries any timeline waits left by an async-compute join.
            const SemaphoreOp acquire{perSurfaceBuffer->presentCompletes[perSurfaceBuffer->currentFrame], 0,
                                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT};
            const SemaphoreOp rendered{perSurfaceBuffer->renderCompletes[imageIndex], 0,
                                       VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
            commandBuffer->SubmitOps({&acquire, 1}, {&rendered, 1},
                                     perSurfaceBuffer->flightFences[perSurfaceBuffer->currentFrame]);
        }

        VkResult presentResult;
        {
            ZoneScopedN("QueuePresent");
            presentResult = swapchain->QueuePresent(presentQueue, perSurfaceBuffer->renderCompletes[imageIndex]);
        }

        if (presentResult == VK_ERROR_OUT_OF_DATE_KHR || presentResult == VK_SUBOPTIMAL_KHR ||
            presentResult == VK_ERROR_SURFACE_LOST_KHR)
        {
            perSurfaceBuffer->framebufferResized = true;
        } else if (presentResult == VK_ERROR_DEVICE_LOST)
        {
            Log::Critical("[RenderSystem] VK_ERROR_DEVICE_LOST during QueuePresent; exiting immediately.");
            std::exit(EXIT_FAILURE);
        } else if (presentResult != VK_SUCCESS)
        {
            CheckVkResult(presentResult);
            Log::Error("Failed to present swap chain image!\n");
        }

        perSurfaceBuffer->currentFrame = (perSurfaceBuffer->currentFrame + 1) % swapchain->GetImageCount();
    }

    uint32_t RenderSystem::GetVkAPIVersion()
    {
        uint32_t apiVersion = 0;

        // vkEnumerateInstanceVersion is available in Vulkan 1.1+
        if (vkEnumerateInstanceVersion(&apiVersion) == VK_SUCCESS)
        {
            const uint32_t major = VK_API_VERSION_MAJOR(apiVersion);
            const uint32_t minor = VK_API_VERSION_MINOR(apiVersion);
            const uint32_t patch = VK_API_VERSION_PATCH(apiVersion);

            return VK_MAKE_VERSION(major, minor, patch);
        }
        return VK_API_VERSION_1_0;
    }
} // namespace SF::Engine
