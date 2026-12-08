// Swapchain half of VulkanDevice.
//
// Sync model (no binary semaphores leak into the public API):
//   AcquireNextImage  -> signals a per-frame-slot binary "acquire" semaphore; the next graphics Submit (or Present,
//                        if nothing was submitted) waits on it exactly once.
//   Present           -> performs a tiny graphics-queue submit that waits on the graphics timeline's latest value
//                        (i.e. every prior graphics submit) and signals a per-image binary "render done" semaphore,
//                        then vkQueuePresentKHR waits on that. Per-image semaphores avoid the classic reuse hazard.
#ifndef NO_SDL_VULKAN_TYPEDEFS
    #define NO_SDL_VULKAN_TYPEDEFS // we use volk's Vulkan types (same as Platform/Windowing/Window.hpp)
#endif

#include "VulkanDevice.hpp"

#include <algorithm>
#include <limits>

#include <SDL3/SDL_vulkan.h>

#include <Rendering/RenderSystem.hpp> // Log

#include "VulkanConvert.hpp"

namespace SF::RHI::Vulkan
{
    namespace
    {
        constexpr size_t QI(QueueType q) { return static_cast<size_t>(q); }

        VkPresentModeKHR ToVk(PresentMode m)
        {
            switch (m)
            {
                case PresentMode::Immediate:    return VK_PRESENT_MODE_IMMEDIATE_KHR;
                case PresentMode::VSync:        return VK_PRESENT_MODE_FIFO_KHR;
                case PresentMode::Mailbox:      return VK_PRESENT_MODE_MAILBOX_KHR;
                case PresentMode::VSyncRelaxed: return VK_PRESENT_MODE_FIFO_RELAXED_KHR;
            }
            return VK_PRESENT_MODE_FIFO_KHR;
        }

        constexpr bool IsHdrColorSpace(VkColorSpaceKHR cs)
        {
            return cs == VK_COLOR_SPACE_HDR10_ST2084_EXT || cs == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT;
        }
    } // namespace

    // ================================================================ create / destroy
    Expected<RhiSwapchain> VulkanDevice::CreateSwapchain(const SwapchainDesc &desc)
    {
        if (!desc.nativeWindow)
            return std::unexpected(Result::InvalidDescription);

        // desc.nativeWindow is an SDL_Window* (Engine::Window::GetWindow()). The platform handle never reaches the
        // public RHI types beyond this opaque pointer, which is what lets a D3D12 backend pull an HWND out of the
        // same SDL window instead.
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        if (!SDL_Vulkan_CreateSurface(static_cast<SDL_Window *>(desc.nativeWindow), instance_->GetInstance(), nullptr,
                                      &surface))
        {
            Engine::Log::Error("[RHI/Vulkan] SDL_Vulkan_CreateSurface failed: {}", SDL_GetError());
            return std::unexpected(Result::SwapchainSurfaceLost);
        }

        VkBool32 presentSupport = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(physicalDevice_->GetPhysicalDevice(), logicalDevice_->GetPresentFamily(),
                                             surface, &presentSupport);
        if (!presentSupport)
        {
            vkDestroySurfaceKHR(instance_->GetInstance(), surface, nullptr);
            Engine::Log::Error("[RHI/Vulkan] Present queue family cannot present to this surface");
            return std::unexpected(Result::SwapchainSurfaceLost);
        }

        SwapchainSlot slot;
        slot.surface           = surface;
        slot.presentMode       = desc.present;
        slot.wantedFormat      = desc.format;
        slot.wantHdr           = desc.hdr;
        slot.wantedImageCount  = desc.imageCount;

        if (const Result r = BuildSwapchain(slot, desc.width, desc.height); Failed(r))
        {
            DestroySwapchainNative(slot);
            return std::unexpected(r);
        }

        const RhiSwapchain h = swapchains_.Acquire(std::move(slot));
        if (!h)
        {
            // slot was moved-from; rebuild a handle to it for cleanup is not possible, so fail loudly instead.
            Engine::Log::Error("[RHI/Vulkan] Swapchain pool exhausted");
            return std::unexpected(Result::OutOfHostMemory);
        }
        return h;
    }

    Result VulkanDevice::BuildSwapchain(SwapchainSlot &s, uint32_t width, uint32_t height)
    {
        const VkPhysicalDevice pd = physicalDevice_->GetPhysicalDevice();

        VkSurfaceCapabilitiesKHR caps = {};
        if (const VkResult vr = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pd, s.surface, &caps); vr != VK_SUCCESS)
            return FromVkResult(vr);

        // ---- extent (0x0 == minimised: leave the old swapchain alone)
        VkExtent2D extent = {width, height};
        if (caps.currentExtent.width != std::numeric_limits<uint32_t>::max())
            extent = caps.currentExtent;
        else
        {
            extent.width  = std::clamp(extent.width, caps.minImageExtent.width, caps.maxImageExtent.width);
            extent.height = std::clamp(extent.height, caps.minImageExtent.height, caps.maxImageExtent.height);
        }
        if (extent.width == 0 || extent.height == 0)
            return Result::NotReady;

        // ---- format
        uint32_t fmtCount = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(pd, s.surface, &fmtCount, nullptr);
        std::vector<VkSurfaceFormatKHR> formats(fmtCount);
        vkGetPhysicalDeviceSurfaceFormatsKHR(pd, s.surface, &fmtCount, formats.data());
        if (formats.empty())
            return Result::UnsupportedFormat;

        auto find = [&](VkFormat f, VkColorSpaceKHR cs) -> const VkSurfaceFormatKHR *
        {
            for (const auto &sf: formats)
                if (sf.format == f && sf.colorSpace == cs)
                    return &sf;
            return nullptr;
        };

        bool anyHdr = false;
        for (const auto &sf: formats)
            anyHdr |= IsHdrColorSpace(sf.colorSpace);
        features_.hdrOutput = anyHdr;

        const VkSurfaceFormatKHR *pick = nullptr;
        if (s.wantHdr)
        {
            pick = find(VK_FORMAT_R16G16B16A16_SFLOAT, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT);
            if (!pick)
                pick = find(VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT);
        }
        if (!pick)
            pick = find(ToVk(s.wantedFormat), VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
        if (!pick)
            pick = find(VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
        if (!pick)
            pick = find(VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
        if (!pick)
            for (const auto &sf: formats)
                if (FromVk(sf.format) != ImageFormat::Undefined)
                {
                    pick = &sf;
                    break;
                }
        if (!pick)
            return Result::UnsupportedFormat;

        // ---- present mode (fall back to FIFO, which is always available)
        uint32_t pmCount = 0;
        vkGetPhysicalDeviceSurfacePresentModesKHR(pd, s.surface, &pmCount, nullptr);
        std::vector<VkPresentModeKHR> modes(pmCount);
        vkGetPhysicalDeviceSurfacePresentModesKHR(pd, s.surface, &pmCount, modes.data());
        VkPresentModeKHR mode = ToVk(s.presentMode);
        if (std::find(modes.begin(), modes.end(), mode) == modes.end())
            mode = VK_PRESENT_MODE_FIFO_KHR;

        // ---- images / transform / alpha / usage
        uint32_t imageCount = std::max(s.wantedImageCount, caps.minImageCount);
        if (caps.maxImageCount > 0)
            imageCount = std::min(imageCount, caps.maxImageCount);

        const VkSurfaceTransformFlagBitsKHR preTransform =
                (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                        ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                        : caps.currentTransform;

        VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        for (auto flag: {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
                         VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR})
            if (caps.supportedCompositeAlpha & flag)
            {
                alpha = flag;
                break;
            }

        VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
            usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)
            usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;

        // ---- tear down the previous incarnation (caller guarantees the device is idle)
        const VkSwapchainKHR old = s.swapchain;
        ReleaseSwapchainImages(s);
        for (auto &sem: s.acquire)
        {
            if (sem)
                vkDestroySemaphore(device_, sem, nullptr);
            sem = VK_NULL_HANDLE;
        }
        s.acquired       = false;
        s.acquirePending = false;

        VkSwapchainCreateInfoKHR ci = {};
        ci.sType                    = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        ci.surface                  = s.surface;
        ci.minImageCount            = imageCount;
        ci.imageFormat              = pick->format;
        ci.imageColorSpace          = pick->colorSpace;
        ci.imageExtent              = extent;
        ci.imageArrayLayers         = 1;
        ci.imageUsage               = usage;
        ci.imageSharingMode         = VK_SHARING_MODE_EXCLUSIVE;
        ci.preTransform             = preTransform;
        ci.compositeAlpha           = alpha;
        ci.presentMode              = mode;
        ci.clipped                  = VK_TRUE;
        ci.oldSwapchain             = old;

        const uint32_t families[2] = {logicalDevice_->GetGraphicsFamily(), logicalDevice_->GetPresentFamily()};
        if (families[0] != families[1])
        {
            ci.imageSharingMode      = VK_SHARING_MODE_CONCURRENT;
            ci.queueFamilyIndexCount = 2;
            ci.pQueueFamilyIndices   = families;
        }

        VkSwapchainKHR created = VK_NULL_HANDLE;
        const VkResult vr      = vkCreateSwapchainKHR(device_, &ci, nullptr, &created);
        if (old)
            vkDestroySwapchainKHR(device_, old, nullptr);
        s.swapchain = VK_NULL_HANDLE;
        if (vr != VK_SUCCESS)
            return FromVkResult(vr);
        s.swapchain = created;

        s.format     = pick->format;
        s.colorSpace = pick->colorSpace;
        s.rhiFormat  = FromVk(pick->format);
        s.hdr        = IsHdrColorSpace(pick->colorSpace);
        s.extent     = extent;

        // ---- images + views registered as ordinary RHI handles (alloc == null => device doesn't free them)
        uint32_t count = 0;
        vkGetSwapchainImagesKHR(device_, created, &count, nullptr);
        std::vector<VkImage> native(count);
        vkGetSwapchainImagesKHR(device_, created, &count, native.data());

        ImageDesc idesc;
        idesc.extent      = {extent.width, extent.height, 1};
        idesc.type        = ImageType::Image2D;
        idesc.format      = s.rhiFormat;
        idesc.usage       = FromVkImageUsage(usage);
        idesc.memory      = MemoryUsage::DeviceLocal;
        idesc.mipLevels   = 1;
        idesc.arrayLayers = 1;
        idesc.samples     = 1;

        for (uint32_t i = 0; i < count; ++i)
        {
            ImageSlot is;
            is.image = native[i];
            is.alloc = nullptr;
            is.desc  = idesc;
            const RhiImage ih = images_.Acquire(std::move(is));
            if (!ih)
                return Result::OutOfHostMemory;
            s.images.push_back(ih);

            ImageViewDesc vd;
            vd.image = ih;
            auto view = CreateImageView(vd);
            if (!view)
                return view.error();
            s.views.push_back(*view);

            VkSemaphoreCreateInfo sci = {};
            sci.sType                 = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            VkSemaphore sem           = VK_NULL_HANDLE;
            if (const VkResult sr = vkCreateSemaphore(device_, &sci, nullptr, &sem); sr != VK_SUCCESS)
                return FromVkResult(sr);
            s.renderDone.push_back(sem);
        }

        for (uint32_t i = 0; i < framesInFlight_; ++i)
        {
            VkSemaphoreCreateInfo sci = {};
            sci.sType                 = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            if (const VkResult sr = vkCreateSemaphore(device_, &sci, nullptr, &s.acquire[i]); sr != VK_SUCCESS)
                return FromVkResult(sr);
        }

        Engine::Log::Info("[RHI/Vulkan] Swapchain {}x{}, {} images, present mode {}, {}", extent.width, extent.height,
                          count, static_cast<int>(mode), s.hdr ? "HDR" : "SDR");
        return Result::Ok;
    }

    void VulkanDevice::ReleaseSwapchainImages(SwapchainSlot &s)
    {
        for (const RhiImageView v: s.views)
            if (auto slot = views_.Release(v))
                vkDestroyImageView(device_, slot->view, nullptr);
        for (const RhiImage i: s.images)
            (void) images_.Release(i); // swapchain-owned; nothing native to free
        for (VkSemaphore sem: s.renderDone)
            if (sem)
                vkDestroySemaphore(device_, sem, nullptr);
        s.views.clear();
        s.images.clear();
        s.renderDone.clear();
    }

    void VulkanDevice::DestroySwapchainNative(SwapchainSlot &s)
    {
        ReleaseSwapchainImages(s);
        for (auto &sem: s.acquire)
        {
            if (sem)
                vkDestroySemaphore(device_, sem, nullptr);
            sem = VK_NULL_HANDLE;
        }
        if (s.swapchain)
            vkDestroySwapchainKHR(device_, s.swapchain, nullptr);
        if (s.surface)
            vkDestroySurfaceKHR(instance_->GetInstance(), s.surface, nullptr);
        s.swapchain = VK_NULL_HANDLE;
        s.surface   = VK_NULL_HANDLE;
    }

    void VulkanDevice::Destroy(RhiSwapchain h)
    {
        // Destroying a swapchain is rare (shutdown / window close): a full idle is the simple correct choice.
        WaitIdle();
        DropPendingAcquires(h);
        if (auto s = swapchains_.Release(h))
            DestroySwapchainNative(*s);
    }

    Result VulkanDevice::ResizeSwapchain(RhiSwapchain sc, uint32_t width, uint32_t height)
    {
        auto *s = swapchains_.Get(sc);
        if (!s)
            return Result::InvalidHandle;
        if (width == 0 || height == 0)
            return Result::NotReady; // minimised; keep the old swapchain until there is something to present to

        WaitIdle();
        DropPendingAcquires(sc);
        return BuildSwapchain(*s, width, height);
    }

    // ================================================================ per-frame
    Result VulkanDevice::AcquireNextImage(RhiSwapchain sc, SwapchainImage &out)
    {
        auto *s = swapchains_.Get(sc);
        if (!s)
            return Result::InvalidHandle;
        if (s->acquired)
            return Result::InvalidState; // previous image was never presented
        if (s->swapchain == VK_NULL_HANDLE)
            return Result::SwapchainOutOfDate;

        const VkSemaphore sem = s->acquire[GetFrameSlot()];
        uint32_t index        = 0;
        const VkResult vr     = vkAcquireNextImageKHR(device_, s->swapchain, std::numeric_limits<uint64_t>::max(), sem,
                                                      VK_NULL_HANDLE, &index);
        if (vr == VK_ERROR_OUT_OF_DATE_KHR)
            return Result::SwapchainOutOfDate; // semaphore was not signalled; caller resizes and retries
        if (vr != VK_SUCCESS && vr != VK_SUBOPTIMAL_KHR)
            return FromVkResult(vr);

        s->imageIndex     = index;
        s->acquired       = true;
        s->acquirePending = true;
        {
            std::lock_guard lock(acquireMutex_);
            pendingAcquires_.push_back({sem, sc});
        }

        out.image = s->images[index];
        out.view  = s->views[index];
        out.index = index;
        return Result::Ok; // SUBOPTIMAL is acceptable; window events drive resize
    }

    Result VulkanDevice::Present(RhiSwapchain sc)
    {
        auto *s = swapchains_.Get(sc);
        if (!s)
            return Result::InvalidHandle;
        if (!s->acquired)
            return Result::InvalidState;

        QueueState &g              = queues_[QI(QueueType::Graphics)];
        const VkSemaphore renderDone = s->renderDone[s->imageIndex];

        std::unique_lock graphicsLock(*g.mutex);

        std::array<VkSemaphoreSubmitInfo, 2> waits{};
        uint32_t nWait = 0;

        // Wait for everything already submitted to the graphics queue.
        if (const uint64_t latest = g.nextValue.load(); latest != 0)
            waits[nWait++] = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, g.timeline, latest,
                              VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0};

        // If no submit consumed the acquire semaphore, consume it here so it can be reused.
        if (s->acquirePending)
        {
            const VkSemaphore acquireSem = s->acquire[GetFrameSlot()];
            waits[nWait++]               = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, acquireSem, 0,
                                            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0};
            s->acquirePending            = false;
            std::lock_guard lock(acquireMutex_);
            std::erase_if(pendingAcquires_, [&](const PendingAcquire &p) { return p.swapchain == sc; });
        }

        const VkSemaphoreSubmitInfo signal = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, renderDone, 0,
                                              VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0};
        VkSubmitInfo2 si                   = {};
        si.sType                           = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        si.waitSemaphoreInfoCount          = nWait;
        si.pWaitSemaphoreInfos             = waits.data();
        si.signalSemaphoreInfoCount        = 1;
        si.pSignalSemaphoreInfos           = &signal;
        if (const VkResult vr = vkQueueSubmit2(g.queue, 1, &si, VK_NULL_HANDLE); vr != VK_SUCCESS)
        {
            s->acquired = false;
            return FromVkResult(vr);
        }

        VkPresentInfoKHR pi   = {};
        pi.sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores    = &renderDone;
        pi.swapchainCount     = 1;
        pi.pSwapchains        = &s->swapchain;
        pi.pImageIndices      = &s->imageIndex;

        const VkQueue presentQueue = logicalDevice_->GetPresentQueue();
        VkResult pr;
        if (presentQueue == g.queue)
            pr = vkQueuePresentKHR(presentQueue, &pi); // already holding the graphics queue's mutex
        else
        {
            graphicsLock.unlock();
            std::lock_guard presentLock(presentMutex_);
            pr = vkQueuePresentKHR(presentQueue, &pi);
        }

        s->acquired = false;
        if (pr == VK_ERROR_DEVICE_LOST)
            Engine::Log::Critical("[RHI/Vulkan] VK_ERROR_DEVICE_LOST during Present");
        return FromVkResult(pr); // OUT_OF_DATE -> SwapchainOutOfDate, SUBOPTIMAL -> Ok
    }

    ImageFormat VulkanDevice::GetSwapchainFormat(RhiSwapchain sc) const
    {
        const auto *s = swapchains_.Get(sc);
        return s ? s->rhiFormat : ImageFormat::Undefined;
    }

    bool VulkanDevice::IsSwapchainHdr(RhiSwapchain sc) const
    {
        const auto *s = swapchains_.Get(sc);
        return s && s->hdr;
    }

    // ================================================================ acquire-semaphore plumbing
    uint32_t VulkanDevice::AttachPendingAcquires(QueueType queue, VkSemaphoreSubmitInfo *waits, uint32_t count,
                                                 uint32_t capacity)
    {
        if (queue != QueueType::Graphics)
            return count;

        std::lock_guard lock(acquireMutex_);
        size_t consumed = 0;
        for (; consumed < pendingAcquires_.size() && count < capacity; ++consumed)
        {
            const PendingAcquire &p = pendingAcquires_[consumed];
            waits[count++]          = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, p.semaphore, 0,
                                       VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0};
            if (auto *s = swapchains_.Get(p.swapchain))
                s->acquirePending = false;
        }
        pendingAcquires_.erase(pendingAcquires_.begin(), pendingAcquires_.begin() + static_cast<ptrdiff_t>(consumed));
        return count;
    }

    void VulkanDevice::DropPendingAcquires(RhiSwapchain sc)
    {
        std::lock_guard lock(acquireMutex_);
        std::erase_if(pendingAcquires_, [&](const PendingAcquire &p) { return p.swapchain == sc; });
    }

} // namespace SF::RHI::Vulkan
