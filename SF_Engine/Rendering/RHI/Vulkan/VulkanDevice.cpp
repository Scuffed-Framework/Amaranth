#include "VulkanDevice.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <set>
#include <type_traits>

#include <Engine/Log/Log.hpp>
#include <Math/Math.hpp>

#include "VulkanConvert.hpp"
#include "VulkanReflect.hpp"

namespace SF::RHI::Vulkan
{
    namespace
    {
        template<typename T>
        uint64_t ToU64(T handle)
        {
            if constexpr (std::is_pointer_v<T>)
                return reinterpret_cast<uint64_t>(handle);
            else
                return static_cast<uint64_t>(handle);
        }

        template<typename T>
        T FromU64(uint64_t v)
        {
            if constexpr (std::is_pointer_v<T>)
                return reinterpret_cast<T>(v);
            else
                return static_cast<T>(v);
        }

        GpuVendor VendorFromId(uint32_t id)
        {
            switch (id)
            {
                case 0x10DE:
                    return GpuVendor::Nvidia;
                case 0x1002:
                    return GpuVendor::Amd;
                case 0x8086:
                    return GpuVendor::Intel;
                case 0x106B:
                    return GpuVendor::Apple;
                case 0x5143:
                    return GpuVendor::Qualcomm;
                case 0x1414:
                    return GpuVendor::Microsoft;
                default:
                    return GpuVendor::Unknown;
            }
        }

        AdapterType AdapterTypeFromVk(VkPhysicalDeviceType t)
        {
            switch (t)
            {
                case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
                    return AdapterType::Discrete;
                case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
                    return AdapterType::Integrated;
                case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
                    return AdapterType::Virtual;
                case VK_PHYSICAL_DEVICE_TYPE_CPU:
                    return AdapterType::Cpu;
                default:
                    return AdapterType::Unknown;
            }
        }

        constexpr size_t QI(QueueType q) { return static_cast<size_t>(q); }
    } // namespace

    // ================================================================ lifetime
    Expected<std::unique_ptr<VulkanDevice>> VulkanDevice::Create(const DeviceDesc &desc)
    {
        std::unique_ptr<VulkanDevice> dev(new VulkanDevice());
        if (const Result r = dev->Initialize(desc); Failed(r))
            return std::unexpected(r);
        return dev;
    }

    VulkanDevice::~VulkanDevice() { Shutdown(); }

    Result VulkanDevice::Initialize(const DeviceDesc &desc)
    {
        framesInFlight_ = std::clamp(desc.framesInFlight, 1u, kMaxFramesInFlight);
        {
            static std::atomic<uint64_t> nextDeviceId{1};
            deviceId_ = nextDeviceId.fetch_add(1);
        }
        debugLabels_ = desc.enableDebugLabels;

        // Instance, adapter selection and device creation live in VulkanContext; it honours DeviceDesc
        // (validation, adapterIndex) and reports failures as Result instead of throwing.
        auto ctx = VulkanContext::Create(desc);
        if (!ctx)
            return ctx.error();
        ctx_         = std::move(*ctx);
        device_      = ctx_->GetLogicalDevice();
        validation_  = ctx_->ValidationEnabled();
        debugLabels_ = debugLabels_ && ctx_->DebugUtilsEnabled();
        if (!desc.pipelineCachePath || !*desc.pipelineCachePath)
            pipelineCachePath_.clear();
        else
            pipelineCachePath_ = desc.pipelineCachePath;

        // Queues. If a type has no queue, alias it onto graphics. Aliased types share one mutex because
        // vkQueueSubmit needs external synchronisation per VkQueue.
        queues_[QI(QueueType::Graphics)].queue  = ctx_->GetGraphicsQueue();
        queues_[QI(QueueType::Graphics)].family = ctx_->GetGraphicsFamily();
        queues_[QI(QueueType::Compute)].queue   = ctx_->GetComputeQueue();
        queues_[QI(QueueType::Compute)].family  = ctx_->GetComputeFamily();
        queues_[QI(QueueType::Transfer)].queue  = ctx_->GetTransferQueue();
        queues_[QI(QueueType::Transfer)].family = ctx_->GetTransferFamily();

        for (size_t i = 0; i < queues_.size(); ++i)
        {
            auto &q = queues_[i];
            if (q.queue == VK_NULL_HANDLE)
            {
                q.queue  = queues_[QI(QueueType::Graphics)].queue;
                q.family = queues_[QI(QueueType::Graphics)].family;
            }
            q.mutex = &queueMutexes_[i];
            for (size_t j = 0; j < i; ++j)
                if (queues_[j].queue == q.queue)
                {
                    q.mutex = queues_[j].mutex;
                    break;
                }
        }

        QueryCapabilities();

        if (const Result r = CreateAllocator(); Failed(r))
            return r;

        // Per-queue timeline semaphores; their values are what BeginFrame waits on.
        for (auto &q: queues_)
        {
            VkSemaphoreTypeCreateInfo typeInfo = {};
            typeInfo.sType                     = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
            typeInfo.semaphoreType             = VK_SEMAPHORE_TYPE_TIMELINE;
            typeInfo.initialValue              = 0;
            VkSemaphoreCreateInfo ci           = {};
            ci.sType                           = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            ci.pNext                           = &typeInfo;
            if (const VkResult vr = vkCreateSemaphore(device_, &ci, nullptr, &q.timeline); vr != VK_SUCCESS)
                return FromVkResult(vr);
        }

        // Pipeline cache: seeded from disk if a path was configured (the driver rejects stale/foreign blobs).
        std::vector<std::byte> cacheData;
        if (!pipelineCachePath_.empty())
            LoadPipelineCacheFile(pipelineCachePath_.c_str(), cacheData);

        VkPipelineCacheCreateInfo pci = {};
        pci.sType                     = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
        pci.initialDataSize           = cacheData.size();
        pci.pInitialData              = cacheData.empty() ? nullptr : cacheData.data();
        if (const VkResult vr = vkCreatePipelineCache(device_, &pci, nullptr, &pipelineCache_); vr != VK_SUCCESS)
            return FromVkResult(vr);

        Engine::Log::Info("[RHI/Vulkan] Device ready: {} ({} frames in flight)", adapter_.name, framesInFlight_);
        return Result::Ok;
    }

    void VulkanDevice::QueryCapabilities()
    {
        const auto &props = ctx_->GetProperties();
        const auto &lim   = props.limits;
        const auto &f10   = ctx_->GetEnabledFeatures();
        const auto &f12   = ctx_->GetVulkan12Features();
        const auto &f13   = ctx_->GetVulkan13Features();
        const auto &mem   = ctx_->GetMemoryProperties();

        // ---- adapter
        adapter_.name          = props.deviceName;
        adapter_.vendorId      = props.vendorID;
        adapter_.deviceId      = props.deviceID;
        adapter_.vendor        = VendorFromId(props.vendorID);
        adapter_.type          = AdapterTypeFromVk(props.deviceType);
        adapter_.driverVersion = props.driverVersion;
        adapter_.apiVersion    = props.apiVersion;
        adapter_.index         = 0;
        adapter_.nativeHandle  = reinterpret_cast<void *>(ctx_->GetPhysicalDevice());
        for (uint32_t i = 0; i < mem.memoryHeapCount; ++i)
        {
            if (mem.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                adapter_.dedicatedVideoMemory += mem.memoryHeaps[i].size;
            else
                adapter_.sharedSystemMemory += mem.memoryHeaps[i].size;
        }

        // ---- features: reported = ENABLED on the logical device (VulkanContext::CreateDevice), not merely supported.
        auto &F               = features_;
        F.dynamicRendering    = f13.dynamicRendering;
        F.synchronization2    = f13.synchronization2;
        F.timelineFences      = f12.timelineSemaphore;
        F.bufferDeviceAddress = f12.bufferDeviceAddress;

        F.descriptorIndexing    = f12.descriptorIndexing && f12.runtimeDescriptorArray;
        F.bindlessSampledImages = F.descriptorIndexing && f12.shaderSampledImageArrayNonUniformIndexing &&
                                  f12.descriptorBindingPartiallyBound &&
                                  f12.descriptorBindingSampledImageUpdateAfterBind;
        F.bindlessStorageImages = F.descriptorIndexing && f12.descriptorBindingStorageImageUpdateAfterBind;
        F.bindlessBuffers       = F.descriptorIndexing && f12.descriptorBindingStorageBufferUpdateAfterBind;

        F.tessellation         = f10.tessellationShader;
        F.geometryShader       = f10.geometryShader;
        F.fillModeNonSolid     = f10.fillModeNonSolid;
        F.wideLines            = f10.wideLines;
        F.samplerAnisotropy    = f10.samplerAnisotropy;
        F.textureCompressionBC = f10.textureCompressionBC;
        F.timestampQueries     = lim.timestampComputeAndGraphics;

        F.depthClamp                = f10.depthClamp;
        F.depthBiasClamp            = f10.depthBiasClamp;
        F.independentBlend          = f10.independentBlend;
        F.pipelineStatistics        = f10.pipelineStatisticsQuery;
        F.multiDrawIndirect         = f10.multiDrawIndirect;
        F.drawIndirectFirstInstance = f10.drawIndirectFirstInstance;
        F.drawIndirectCount         = f12.drawIndirectCount;
        F.shaderInt16               = f10.shaderInt16;
        F.shaderInt64               = f10.shaderInt64;
        F.shaderFloat64             = f10.shaderFloat64;
        F.shaderFloat16             = f12.shaderFloat16;
        F.meshShader                = ctx_->MeshShaderEnabled();
        F.taskShader                = ctx_->MeshShaderEnabled(); // task is optional in practice; refined when needed
        F.memoryBudgetQuery         = ctx_->MemoryBudgetEnabled();
        // Not enabled by VulkanContext yet: ray tracing (accel structure / RT pipeline / ray query), VRS,
        // descriptor buffer / heap, device-generated commands, conservative rasterisation.

        F.asyncCompute      = queues_[QI(QueueType::Compute)].family != queues_[QI(QueueType::Graphics)].family;
        F.dedicatedTransfer = queues_[QI(QueueType::Transfer)].family != queues_[QI(QueueType::Graphics)].family &&
                              queues_[QI(QueueType::Transfer)].family != queues_[QI(QueueType::Compute)].family;

        // ---- limits
        auto &L                              = limits_;
        L.maxImageDimension1D                = lim.maxImageDimension1D;
        L.maxImageDimension2D                = lim.maxImageDimension2D;
        L.maxImageDimension3D                = lim.maxImageDimension3D;
        L.maxImageDimensionCube              = lim.maxImageDimensionCube;
        L.maxImageArrayLayers                = lim.maxImageArrayLayers;
        L.maxColorAttachments                = lim.maxColorAttachments;
        L.maxFramebufferWidth                = lim.maxFramebufferWidth;
        L.maxFramebufferHeight               = lim.maxFramebufferHeight;
        L.maxBindGroups                      = lim.maxBoundDescriptorSets;
        L.maxPushConstantSize                = lim.maxPushConstantsSize;
        L.maxUniformBufferRange              = lim.maxUniformBufferRange;
        L.maxStorageBufferRange              = lim.maxStorageBufferRange;
        L.minUniformBufferOffsetAlignment    = static_cast<uint32_t>(lim.minUniformBufferOffsetAlignment);
        L.minStorageBufferOffsetAlignment    = static_cast<uint32_t>(lim.minStorageBufferOffsetAlignment);
        L.optimalBufferCopyOffsetAlignment   = static_cast<uint32_t>(lim.optimalBufferCopyOffsetAlignment);
        L.optimalBufferCopyRowPitchAlignment = static_cast<uint32_t>(lim.optimalBufferCopyRowPitchAlignment);
        for (int i = 0; i < 3; ++i)
        {
            L.maxComputeWorkGroupSize[i]  = lim.maxComputeWorkGroupSize[i];
            L.maxComputeWorkGroupCount[i] = lim.maxComputeWorkGroupCount[i];
        }
        L.maxComputeSharedMemory   = lim.maxComputeSharedMemorySize;
        L.maxTessellationPatchSize = lim.maxTessellationPatchSize;
        L.maxSamplerAnisotropy     = lim.maxSamplerAnisotropy;
        L.sampleCounts             = lim.framebufferColorSampleCounts & lim.framebufferDepthSampleCounts;
        L.timestampPeriodNs        = lim.timestampPeriod;
        L.maxFramesInFlight        = kMaxFramesInFlight;

        const auto idx             = ctx_->GetDescriptorIndexingProperties();
        L.maxBindlessSampledImages = idx.maxDescriptorSetUpdateAfterBindSampledImages;
        L.maxBindlessStorageImages = idx.maxDescriptorSetUpdateAfterBindStorageImages;
        L.maxBindlessBuffers       = idx.maxDescriptorSetUpdateAfterBindStorageBuffers;
        L.maxBindlessSamplers      = idx.maxDescriptorSetUpdateAfterBindSamplers;
    }

    Result VulkanDevice::CreateAllocator()
    {
        VmaVulkanFunctions fns    = {};
        fns.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
        fns.vkGetDeviceProcAddr   = vkGetDeviceProcAddr;

        VmaAllocatorCreateInfo ci = {};
        ci.vulkanApiVersion       = VK_API_VERSION_1_3;
        ci.physicalDevice         = ctx_->GetPhysicalDevice();
        ci.device                 = device_;
        ci.instance               = ctx_->GetInstance();
        ci.pVulkanFunctions       = &fns;
        if (features_.bufferDeviceAddress)
            ci.flags |= VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
        if (ctx_->MemoryBudgetEnabled())
            ci.flags |= VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;

        if (const VkResult vr = vmaCreateAllocator(&ci, &allocator_); vr != VK_SUCCESS)
        {
            Engine::Log::Error("[RHI/Vulkan] vmaCreateAllocator failed ({})", static_cast<int>(vr));
            return FromVkResult(vr);
        }
        return Result::Ok;
    }

    void VulkanDevice::Shutdown()
    {
        if (!device_)
            return;

        WaitIdle();
        ShutdownRuntimeObjects();

        // Anything still live is a leak by the caller; free it so shutdown is clean, but say so.
        uint32_t leaked = 0;
        auto retireNow  = [&](const Retired &r)
        {
            ++leaked;
            DestroyNative(r);
        };
        buffers_.ForEachLive([&](auto, const BufferSlot &s)
                             { retireNow({Retired::Kind::Buffer, 0, ToU64(s.buffer), s.alloc, 0}); });
        images_.ForEachLive(
                [&](auto, const ImageSlot &s)
                {
                    if (s.alloc)
                        retireNow({Retired::Kind::Image, 0, ToU64(s.image), s.alloc, 0});
                });
        views_.ForEachLive([&](auto, const ViewSlot &s)
                           { retireNow({Retired::Kind::ImageView, 0, ToU64(s.view), nullptr, 0}); });
        samplers_.ForEachLive([&](auto, const SamplerSlot &s)
                              { retireNow({Retired::Kind::Sampler, 0, ToU64(s.sampler), nullptr, 0}); });
        shaders_.ForEachLive([&](auto, const ShaderSlot &s)
                             { retireNow({Retired::Kind::Shader, 0, ToU64(s.module), nullptr, 0}); });
        fences_.ForEachLive([&](auto, const FenceSlot &s)
                            { retireNow({Retired::Kind::Semaphore, 0, ToU64(s.semaphore), nullptr, 0}); });
        if (leaked)
            Engine::Log::Warning("[RHI/Vulkan] {} RHI resources were still alive at device shutdown", leaked);

        ReleaseRetired(~0ull);
        ShutdownDescriptorsAndPipelines(); // after the retire queue drains: DescriptorSet retirements need the pools

        for (auto &q: queues_)
        {
            if (q.timeline)
                vkDestroySemaphore(device_, q.timeline, nullptr);
            q.timeline = VK_NULL_HANDLE;
        }
        if (!pipelineCachePath_.empty())
            (void) SavePipelineCache(nullptr);
        if (pipelineCache_)
            vkDestroyPipelineCache(device_, pipelineCache_, nullptr);
        if (allocator_)
            vmaDestroyAllocator(allocator_);

        pipelineCache_ = VK_NULL_HANDLE;
        allocator_     = nullptr;
        device_        = VK_NULL_HANDLE;
        ctx_.reset(); // destroys VkDevice, debug messenger, VkInstance (in that order)
    }

    // ================================================================ reporting
    bool VulkanDevice::SupportsFormat(ImageFormat format, ImageUsageFlags usage) const
    {
        const VkFormat vk = ToVk(format);
        if (vk == VK_FORMAT_UNDEFINED)
            return false;

        VkFormatProperties props = {};
        vkGetPhysicalDeviceFormatProperties(ctx_->GetPhysicalDevice(), vk, &props);
        const VkFormatFeatureFlags have = props.optimalTilingFeatures;

        auto need = [&](ImageUsageFlags u, VkFormatFeatureFlags f) { return !HasFlag(usage, u) || (have & f) == f; };
        return need(ImageUsageFlags::Sampled, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) &&
               need(ImageUsageFlags::Storage, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) &&
               need(ImageUsageFlags::ColorAttachment, VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) &&
               need(ImageUsageFlags::DepthStencil, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) &&
               need(ImageUsageFlags::TransferSrc, VK_FORMAT_FEATURE_TRANSFER_SRC_BIT) &&
               need(ImageUsageFlags::TransferDst, VK_FORMAT_FEATURE_TRANSFER_DST_BIT);
    }

    MemoryBudget VulkanDevice::QueryMemoryBudget() const
    {
        VmaBudget budgets[VK_MAX_MEMORY_HEAPS] = {};
        vmaGetHeapBudgets(allocator_, budgets);

        const auto &mem = ctx_->GetMemoryProperties();
        MemoryBudget out;
        for (uint32_t i = 0; i < mem.memoryHeapCount; ++i)
        {
            const bool local = (mem.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0;
            (local ? out.deviceLocalUsage : out.hostVisibleUsage) += budgets[i].usage;
            (local ? out.deviceLocalBudget : out.hostVisibleBudget) += budgets[i].budget;
        }
        return out;
    }

    DeviceStats VulkanDevice::GetStats() const
    {
        DeviceStats s;
        s.liveBuffers    = buffers_.LiveCount();
        s.liveImages     = images_.LiveCount();
        s.livePipelines  = pipelines_.LiveCount();
        s.liveBindGroups = bindGroups_.LiveCount();
        {
            std::lock_guard lock(retireMutex_);
            s.pendingDestructions = static_cast<uint32_t>(retired_.size());
        }
        s.frameIndex = frameIndex_;
        return s;
    }

    // ================================================================ validation
    Result VulkanDevice::ValidateBufferDesc(const BufferDesc &desc) const
    {
        if (desc.size == 0 || desc.usage == BufferUsageFlags::None)
            return Result::InvalidDescription;
        if (HasFlag(desc.usage, BufferUsageFlags::AccelerationStructure) && !features_.accelerationStructure)
            return Result::UnsupportedFeature;
        return Result::Ok;
    }

    Result VulkanDevice::ValidateImageDesc(const ImageDesc &d) const
    {
        if (d.format == ImageFormat::Undefined || d.usage == ImageUsageFlags::None)
            return Result::InvalidDescription;
        if (d.extent.x == 0 || d.extent.y == 0 || d.extent.z == 0 || d.arrayLayers == 0)
            return Result::InvalidDescription;
        if (d.memory != MemoryUsage::DeviceLocal)
            return Result::InvalidDescription; // host-visible images (linear tiling) are not supported

        switch (d.type)
        {
            case ImageType::Image1D:
                if (d.extent.y != 1 || d.extent.z != 1 || d.extent.x > limits_.maxImageDimension1D)
                    return Result::InvalidDescription;
                break;
            case ImageType::Image2D:
                if (d.extent.z != 1 || d.extent.x > limits_.maxImageDimension2D ||
                    d.extent.y > limits_.maxImageDimension2D)
                    return Result::InvalidDescription;
                break;
            case ImageType::Cube:
                if (d.extent.z != 1 || d.extent.x != d.extent.y || d.arrayLayers % 6 != 0 ||
                    d.extent.x > limits_.maxImageDimensionCube)
                    return Result::InvalidDescription;
                break;
            case ImageType::Image3D:
                if (d.arrayLayers != 1 || d.extent.x > limits_.maxImageDimension3D ||
                    d.extent.y > limits_.maxImageDimension3D || d.extent.z > limits_.maxImageDimension3D)
                    return Result::InvalidDescription;
                break;
        }
        if (d.arrayLayers > limits_.maxImageArrayLayers)
            return Result::InvalidDescription;

        const uint32_t maxDim = std::max({d.extent.x, d.extent.y, d.extent.z});
        if (d.mipLevels > static_cast<uint32_t>(std::bit_width(maxDim)))
            return Result::InvalidDescription;

        if (d.samples == 0 || (d.samples & (d.samples - 1)) != 0)
            return Result::InvalidDescription;
        if (d.samples > 1 &&
            ((limits_.sampleCounts & d.samples) == 0 || d.mipLevels > 1 || d.type != ImageType::Image2D))
            return Result::InvalidDescription;

        if (IsDepth(d.format) && HasFlag(d.usage, ImageUsageFlags::ColorAttachment))
            return Result::InvalidDescription;
        if (!IsDepth(d.format) && HasFlag(d.usage, ImageUsageFlags::DepthStencil))
            return Result::InvalidDescription;
        if (IsCompressed(d.format) &&
            (HasFlag(d.usage, ImageUsageFlags::ColorAttachment) || HasFlag(d.usage, ImageUsageFlags::Storage)))
            return Result::InvalidDescription;

        if (!SupportsFormat(d.format, d.usage))
            return Result::UnsupportedFormat;
        return Result::Ok;
    }

    // ================================================================ deferred destruction
    void VulkanDevice::Retire(Retired item)
    {
        item.stamp = frameIndex_.load(std::memory_order_relaxed);
        std::lock_guard lock(retireMutex_);
        retired_.push_back(item);
    }

    void VulkanDevice::ReleaseRetired(uint64_t upToStamp)
    {
        std::vector<Retired> batch;
        {
            std::lock_guard lock(retireMutex_);
            while (!retired_.empty() && retired_.front().stamp <= upToStamp)
            {
                batch.push_back(retired_.front());
                retired_.pop_front();
            }
        }
        for (const auto &r: batch)
            DestroyNative(r);
    }

    void VulkanDevice::DestroyNative(const Retired &r) const
    {
        switch (r.kind)
        {
            case Retired::Kind::Buffer:
                vmaDestroyBuffer(allocator_, FromU64<VkBuffer>(r.native), r.alloc);
                break;
            case Retired::Kind::Image:
                vmaDestroyImage(allocator_, FromU64<VkImage>(r.native), r.alloc);
                break;
            case Retired::Kind::ImageView:
                vkDestroyImageView(device_, FromU64<VkImageView>(r.native), nullptr);
                break;
            case Retired::Kind::Sampler:
                vkDestroySampler(device_, FromU64<VkSampler>(r.native), nullptr);
                break;
            case Retired::Kind::Shader:
                vkDestroyShaderModule(device_, FromU64<VkShaderModule>(r.native), nullptr);
                break;
            case Retired::Kind::Semaphore:
                vkDestroySemaphore(device_, FromU64<VkSemaphore>(r.native), nullptr);
                break;
            case Retired::Kind::DescriptorSetLayout:
                vkDestroyDescriptorSetLayout(device_, FromU64<VkDescriptorSetLayout>(r.native), nullptr);
                break;
            case Retired::Kind::Pipeline:
                vkDestroyPipeline(device_, FromU64<VkPipeline>(r.native), nullptr);
                break;
            case Retired::Kind::PipelineLayout:
                vkDestroyPipelineLayout(device_, FromU64<VkPipelineLayout>(r.native), nullptr);
                break;
            case Retired::Kind::QueryPool:
                vkDestroyQueryPool(device_, FromU64<VkQueryPool>(r.native), nullptr);
                break;
            case Retired::Kind::DescriptorSet:
                ReleaseDescriptorSet(static_cast<uint32_t>(r.native2));
                break;
        }
    }

    void VulkanDevice::SetObjectName(VkObjectType type, uint64_t handle, const char *name) const
    {
        if (!debugLabels_ || !name || !vkSetDebugUtilsObjectNameEXT)
            return;
        VkDebugUtilsObjectNameInfoEXT info = {};
        info.sType                         = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
        info.objectType                    = type;
        info.objectHandle                  = handle;
        info.pObjectName                   = name;
        vkSetDebugUtilsObjectNameEXT(device_, &info);
    }

    // ================================================================ buffers
    Expected<RhiBuffer> VulkanDevice::CreateBuffer(const BufferDesc &desc, std::span<const std::byte> initialData)
    {
        if (const Result r = ValidateBufferDesc(desc); Failed(r))
            return std::unexpected(r);
        if (initialData.size() > desc.size)
            return std::unexpected(Result::InvalidDescription);

        BufferUsageFlags usage = desc.usage;
        if (desc.memory == MemoryUsage::DeviceLocal)
            usage |= BufferUsageFlags::TransferDst; // enables UploadBuffer / initialData

        VkBufferCreateInfo bi = {};
        bi.sType              = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size               = desc.size;
        bi.usage              = ToVk(usage);
        bi.sharingMode        = VK_SHARING_MODE_EXCLUSIVE;
        if (features_.bufferDeviceAddress)
            bi.usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

        VmaAllocationCreateInfo ai = {};
        switch (desc.memory)
        {
            case MemoryUsage::DeviceLocal:
                ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
                break;
            case MemoryUsage::Upload:
                ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
                ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
                break;
            case MemoryUsage::Readback:
                ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
                ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
                break;
            case MemoryUsage::Dynamic:
                ai.usage = VMA_MEMORY_USAGE_AUTO;
                ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
                break;
        }

        BufferSlot slot;
        slot.size   = desc.size;
        slot.usage  = usage;
        slot.memory = desc.memory;

        VmaAllocationInfo info = {};
        if (const VkResult vr = vmaCreateBuffer(allocator_, &bi, &ai, &slot.buffer, &slot.alloc, &info);
            vr != VK_SUCCESS)
            return std::unexpected(FromVkResult(vr));
        slot.mapped = static_cast<std::byte *>(info.pMappedData);

        if (features_.bufferDeviceAddress)
        {
            VkBufferDeviceAddressInfo addr = {};
            addr.sType                     = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
            addr.buffer                    = slot.buffer;
            slot.address                   = vkGetBufferDeviceAddress(device_, &addr);
        }

        VkBuffer nativeBuffer = slot.buffer;
        VmaAllocation alloc   = slot.alloc;
        std::byte *mapped     = slot.mapped;

        const RhiBuffer h = buffers_.Acquire(std::move(slot));
        if (!h)
        {
            vmaDestroyBuffer(allocator_, nativeBuffer, alloc);
            return std::unexpected(Result::OutOfHostMemory);
        }
        SetObjectName(VK_OBJECT_TYPE_BUFFER, ToU64(nativeBuffer), desc.debugName);

        if (!initialData.empty())
        {
            Result r = Result::Ok;
            if (mapped)
            {
                std::memcpy(mapped, initialData.data(), initialData.size());
                vmaFlushAllocation(allocator_, alloc, 0, initialData.size());
            } else
                r = UploadBuffer(h, 0, initialData);

            if (Failed(r))
            {
                Destroy(h);
                return std::unexpected(r);
            }
        }
        return h;
    }

    void VulkanDevice::Destroy(RhiBuffer h)
    {
        if (auto s = buffers_.Release(h))
            Retire({Retired::Kind::Buffer, 0, ToU64(s->buffer), s->alloc, 0});
    }

    std::byte *VulkanDevice::GetMappedPointer(RhiBuffer buffer)
    {
        const auto *s = buffers_.Get(buffer);
        return s ? s->mapped : nullptr;
    }

    void VulkanDevice::FlushMappedRange(RhiBuffer buffer, uint64_t offset, uint64_t size)
    {
        if (const auto *s = buffers_.Get(buffer); s && s->mapped)
            vmaFlushAllocation(allocator_, s->alloc, offset, size == ~0ull ? VK_WHOLE_SIZE : size);
    }

    void VulkanDevice::InvalidateMappedRange(RhiBuffer buffer, uint64_t offset, uint64_t size)
    {
        if (const auto *s = buffers_.Get(buffer); s && s->mapped)
            vmaInvalidateAllocation(allocator_, s->alloc, offset, size == ~0ull ? VK_WHOLE_SIZE : size);
    }

    uint64_t VulkanDevice::GetBufferDeviceAddress(RhiBuffer buffer) const
    {
        const auto *s = buffers_.Get(buffer);
        return s ? s->address : 0;
    }

    uint64_t VulkanDevice::GetBufferSize(RhiBuffer buffer) const
    {
        const auto *s = buffers_.Get(buffer);
        return s ? s->size : 0;
    }

    uint64_t VulkanDevice::GetNativeBuffer(RhiBuffer buffer) const
    {
        const auto *s = buffers_.Get(buffer);
        return s ? ToU64(s->buffer) : 0;
    }

    // ================================================================ images
    Expected<RhiImage> VulkanDevice::CreateImage(const ImageDesc &requested)
    {
        if (const Result r = ValidateImageDesc(requested); Failed(r))
            return std::unexpected(r);

        ImageDesc desc = requested;
        if (desc.mipLevels == 0) // 0 = full chain
            desc.mipLevels =
                    static_cast<uint32_t>(std::bit_width(std::max({desc.extent.x, desc.extent.y, desc.extent.z})));

        VkImageCreateInfo ci = {};
        ci.sType             = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ci.format            = ToVk(desc.format);
        ci.mipLevels         = desc.mipLevels;
        ci.arrayLayers       = desc.arrayLayers;
        ci.samples           = ToVkSamples(desc.samples);
        ci.tiling            = VK_IMAGE_TILING_OPTIMAL;
        ci.usage             = ToVk(desc.usage);
        ci.sharingMode       = VK_SHARING_MODE_EXCLUSIVE;
        ci.initialLayout     = VK_IMAGE_LAYOUT_UNDEFINED;

        switch (desc.type)
        {
            case ImageType::Image1D:
                ci.imageType = VK_IMAGE_TYPE_1D;
                ci.extent    = {desc.extent.x, 1, 1};
                break;
            case ImageType::Image2D:
                ci.imageType = VK_IMAGE_TYPE_2D;
                ci.extent    = {desc.extent.x, desc.extent.y, 1};
                break;
            case ImageType::Cube:
                ci.imageType = VK_IMAGE_TYPE_2D;
                ci.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
                ci.extent = {desc.extent.x, desc.extent.y, 1};
                break;
            case ImageType::Image3D:
                ci.imageType = VK_IMAGE_TYPE_3D;
                ci.extent    = {desc.extent.x, desc.extent.y, desc.extent.z};
                break;
        }

        VmaAllocationCreateInfo ai = {};
        ai.usage                   = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        if (HasFlag(desc.usage, ImageUsageFlags::ColorAttachment) || HasFlag(desc.usage, ImageUsageFlags::DepthStencil))
            ai.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT; // render targets: dedicated, per vendor guidance

        ImageSlot slot;
        slot.desc           = desc;
        slot.desc.debugName = nullptr; // never keep caller-owned pointers
        if (const VkResult vr = vmaCreateImage(allocator_, &ci, &ai, &slot.image, &slot.alloc, nullptr);
            vr != VK_SUCCESS)
            return std::unexpected(FromVkResult(vr));

        VkImage native      = slot.image;
        VmaAllocation alloc = slot.alloc;
        const RhiImage h    = images_.Acquire(std::move(slot));
        if (!h)
        {
            vmaDestroyImage(allocator_, native, alloc);
            return std::unexpected(Result::OutOfHostMemory);
        }
        SetObjectName(VK_OBJECT_TYPE_IMAGE, ToU64(native), desc.debugName);
        return h;
    }

    void VulkanDevice::Destroy(RhiImage h)
    {
        if (auto s = images_.Release(h); s && s->alloc) // swapchain images (alloc == null) are not ours
            Retire({Retired::Kind::Image, 0, ToU64(s->image), s->alloc, 0});
    }

    const ImageDesc *VulkanDevice::GetImageDesc(RhiImage image) const
    {
        const auto *s = images_.Get(image);
        return s ? &s->desc : nullptr;
    }

    uint64_t VulkanDevice::GetNativeImage(RhiImage image) const
    {
        const auto *s = images_.Get(image);
        return s ? ToU64(s->image) : 0;
    }

    Expected<RhiImageView> VulkanDevice::CreateImageView(const ImageViewDesc &desc)
    {
        const auto *img = images_.Get(desc.image);
        if (!img)
            return std::unexpected(Result::InvalidHandle);
        const ImageDesc &id = img->desc;

        const ImageFormat fmt = desc.format == ImageFormat::Undefined ? id.format : desc.format;
        if (ToVk(fmt) == VK_FORMAT_UNDEFINED)
            return std::unexpected(Result::UnsupportedFormat);

        const uint32_t mipCount   = desc.mipCount == ~0u ? id.mipLevels - desc.baseMip : desc.mipCount;
        const uint32_t layerCount = desc.layerCount == ~0u ? id.arrayLayers - desc.baseLayer : desc.layerCount;
        if (desc.baseMip >= id.mipLevels || desc.baseMip + mipCount > id.mipLevels ||
            desc.baseLayer >= id.arrayLayers || desc.baseLayer + layerCount > id.arrayLayers || mipCount == 0 ||
            layerCount == 0)
            return std::unexpected(Result::InvalidDescription);

        VkImageViewCreateInfo vi = {};
        vi.sType                 = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vi.image                 = img->image;
        vi.format                = ToVk(fmt);
        vi.components = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                         VK_COMPONENT_SWIZZLE_IDENTITY};
        vi.subresourceRange = {AspectOf(fmt), desc.baseMip, mipCount, desc.baseLayer, layerCount};

        // Array-ness follows the image: an array image always yields array views (even of 1 layer).
        switch (id.type)
        {
            case ImageType::Image1D:
                vi.viewType = id.arrayLayers > 1 ? VK_IMAGE_VIEW_TYPE_1D_ARRAY : VK_IMAGE_VIEW_TYPE_1D;
                break;
            case ImageType::Image2D:
                vi.viewType = id.arrayLayers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
                break;
            case ImageType::Cube:
                if (desc.asArray)
                    vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY; // storage / per-face access to a cube image
                else
                    vi.viewType = layerCount == 6 ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
                break;
            case ImageType::Image3D:
                vi.viewType = VK_IMAGE_VIEW_TYPE_3D;
                break;
        }

        ViewSlot slot;
        slot.image = desc.image;
        if (const VkResult vr = vkCreateImageView(device_, &vi, nullptr, &slot.view); vr != VK_SUCCESS)
            return std::unexpected(FromVkResult(vr));

        VkImageView native   = slot.view;
        const RhiImageView h = views_.Acquire(std::move(slot));
        if (!h)
        {
            vkDestroyImageView(device_, native, nullptr);
            return std::unexpected(Result::OutOfHostMemory);
        }
        return h;
    }

    void VulkanDevice::Destroy(RhiImageView h)
    {
        if (auto s = views_.Release(h))
            Retire({Retired::Kind::ImageView, 0, ToU64(s->view), nullptr, 0});
    }

    uint64_t VulkanDevice::GetNativeImageView(RhiImageView view) const
    {
        const auto *s = views_.Get(view);
        return s ? ToU64(s->view) : 0;
    }

    // ================================================================ samplers / shaders / fences
    Expected<RhiSampler> VulkanDevice::CreateSampler(const SamplerDesc &d)
    {
        VkSamplerCreateInfo si = {};
        si.sType               = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        si.magFilter           = ToVk(d.magFilter);
        si.minFilter           = ToVk(d.minFilter);
        si.mipmapMode          = ToVk(d.mipmap);
        si.addressModeU        = ToVk(d.u);
        si.addressModeV        = ToVk(d.v);
        si.addressModeW        = ToVk(d.w);
        si.minLod              = d.minLod;
        si.maxLod              = d.maxLod;
        si.borderColor         = ToVk(d.border);
        if (features_.samplerAnisotropy && d.maxAnisotropy > 1.f)
        {
            si.anisotropyEnable = VK_TRUE;
            si.maxAnisotropy    = std::min(d.maxAnisotropy, limits_.maxSamplerAnisotropy);
        }
        if (d.compareEnable)
        {
            si.compareEnable = VK_TRUE;
            si.compareOp     = ToVk(d.compareOp);
        }

        SamplerSlot slot;
        if (const VkResult vr = vkCreateSampler(device_, &si, nullptr, &slot.sampler); vr != VK_SUCCESS)
            return std::unexpected(FromVkResult(vr));

        VkSampler native   = slot.sampler;
        const RhiSampler h = samplers_.Acquire(std::move(slot));
        if (!h)
        {
            vkDestroySampler(device_, native, nullptr);
            return std::unexpected(Result::OutOfHostMemory);
        }
        return h;
    }

    void VulkanDevice::Destroy(RhiSampler h)
    {
        if (auto s = samplers_.Release(h))
            Retire({Retired::Kind::Sampler, 0, ToU64(s->sampler), nullptr, 0});
    }

    Expected<RhiShader> VulkanDevice::CreateShader(const ShaderDesc &d)
    {
        if (d.stage == ShaderStage::None || d.bytecode.empty() || d.bytecode.size() % 4 != 0)
            return std::unexpected(Result::InvalidDescription);

        uint32_t magic = 0;
        std::memcpy(&magic, d.bytecode.data(), sizeof(magic));
        if (magic != 0x07230203u) // not SPIR-V (e.g. DXIL handed to the Vulkan backend)
            return std::unexpected(Result::ShaderCreationFailed);

        if (HasFlag(d.stage, ShaderStage::TessControl) && !features_.tessellation)
            return std::unexpected(Result::UnsupportedFeature);
        if (HasFlag(d.stage, ShaderStage::Mesh) && !features_.meshShader)
            return std::unexpected(Result::UnsupportedFeature);

        VkShaderModuleCreateInfo ci = {};
        ci.sType                    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        ci.codeSize                 = d.bytecode.size();
        ci.pCode                    = reinterpret_cast<const uint32_t *>(d.bytecode.data());

        ShaderSlot slot;
        slot.stage      = d.stage;
        slot.entry      = d.entryPoint;
        slot.reflection = ReflectSpirv(d.bytecode, d.stage, d.entryPoint);
        if (!slot.reflection.valid)
            Engine::Log::Warning(
                    "[RHI/Vulkan] Shader '{}' could not be reflected; pipeline validation is skipped for it",
                    d.debugName ? d.debugName : "<unnamed>");
        if (const VkResult vr = vkCreateShaderModule(device_, &ci, nullptr, &slot.module); vr != VK_SUCCESS)
            return std::unexpected(Result::ShaderCreationFailed);

        VkShaderModule native = slot.module;
        const RhiShader h     = shaders_.Acquire(std::move(slot));
        if (!h)
        {
            vkDestroyShaderModule(device_, native, nullptr);
            return std::unexpected(Result::OutOfHostMemory);
        }
        SetObjectName(VK_OBJECT_TYPE_SHADER_MODULE, ToU64(native), d.debugName);
        return h;
    }

    void VulkanDevice::Destroy(RhiShader h)
    {
        if (auto s = shaders_.Release(h))
            Retire({Retired::Kind::Shader, 0, ToU64(s->module), nullptr, 0});
    }

    Expected<RhiFence> VulkanDevice::CreateFence(uint64_t initialValue)
    {
        VkSemaphoreTypeCreateInfo typeInfo = {};
        typeInfo.sType                     = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
        typeInfo.semaphoreType             = VK_SEMAPHORE_TYPE_TIMELINE;
        typeInfo.initialValue              = initialValue;
        VkSemaphoreCreateInfo ci           = {};
        ci.sType                           = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        ci.pNext                           = &typeInfo;

        FenceSlot slot;
        if (const VkResult vr = vkCreateSemaphore(device_, &ci, nullptr, &slot.semaphore); vr != VK_SUCCESS)
            return std::unexpected(FromVkResult(vr));

        VkSemaphore native = slot.semaphore;
        const RhiFence h   = fences_.Acquire(std::move(slot));
        if (!h)
        {
            vkDestroySemaphore(device_, native, nullptr);
            return std::unexpected(Result::OutOfHostMemory);
        }
        return h;
    }

    void VulkanDevice::Destroy(RhiFence h)
    {
        if (auto s = fences_.Release(h))
            Retire({Retired::Kind::Semaphore, 0, ToU64(s->semaphore), nullptr, 0});
    }

    Result VulkanDevice::WaitFence(RhiFence fence, uint64_t value, uint64_t timeoutNs)
    {
        const auto *s = fences_.Get(fence);
        if (!s)
            return Result::InvalidHandle;
        VkSemaphoreWaitInfo wi = {};
        wi.sType               = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
        wi.semaphoreCount      = 1;
        wi.pSemaphores         = &s->semaphore;
        wi.pValues             = &value;
        const VkResult vr      = vkWaitSemaphores(device_, &wi, timeoutNs);
        return vr == VK_SUCCESS ? Result::Ok : (vr == VK_TIMEOUT ? Result::Timeout : FromVkResult(vr));
    }

    Result VulkanDevice::GetFenceValue(RhiFence fence, uint64_t &outValue)
    {
        const auto *s = fences_.Get(fence);
        if (!s)
            return Result::InvalidHandle;
        return FromVkResult(vkGetSemaphoreCounterValue(device_, s->semaphore, &outValue));
    }

    // ================================================================ submission / frames
    Result VulkanDevice::Submit(const SubmitInfo &info)
    {
        constexpr size_t kMax = 16;
        if (info.lists.size() > kMax || info.waits.size() > kMax || info.signals.size() >= kMax)
            return Result::InvalidDescription;

        std::array<VkCommandBufferSubmitInfo, kMax> cmds{};
        std::array<VkSemaphoreSubmitInfo, kMax + 4> waits{}; // +4: swapchain acquire semaphores attached below
        std::array<VkSemaphoreSubmitInfo, kMax + 1> signals{};

        uint32_t nCmd = 0;
        for (CommandList *l: info.lists)
        {
            if (!l)
                return Result::InvalidHandle;
            if (l->GetQueueType() != info.queue)
                return Result::InvalidState; // list recorded for a different queue type
            auto *native = static_cast<VkCommandBuffer>(l->GetNativeHandle());
            if (!native)
                return Result::InvalidState; // not a Vulkan list
            cmds[nCmd++] = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, nullptr, native, 0};
        }

        uint32_t nWait = 0;
        for (const FenceWait &w: info.waits)
        {
            const auto *f = fences_.Get(w.fence);
            if (!f)
                return Result::InvalidHandle;
            waits[nWait++] = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, f->semaphore, w.value,
                              VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,    0};
        }

        uint32_t nSignal = 0;
        for (const FenceSignal &s: info.signals)
        {
            const auto *f = fences_.Get(s.fence);
            if (!f)
                return Result::InvalidHandle;
            signals[nSignal++] = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, f->semaphore, s.value,
                                  VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,    0};
        }

        QueueState &q = queues_[QI(info.queue)];
        std::lock_guard lock(*q.mutex);

        // First graphics submit after AcquireNextImage waits on that swapchain's acquire semaphore.
        nWait = AttachPendingAcquires(info.queue, waits.data(), nWait, static_cast<uint32_t>(waits.size()));

        // Internal per-queue timeline: BeginFrame waits on the last value submitted from each frame slot.
        const uint64_t value = q.nextValue.fetch_add(1) + 1;
        signals[nSignal++]   = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, q.timeline, value,
                                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,    0};
        slotWait_[GetFrameSlot()][QI(info.queue)] = value;

        VkSubmitInfo2 si            = {};
        si.sType                    = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        si.waitSemaphoreInfoCount   = nWait;
        si.pWaitSemaphoreInfos      = waits.data();
        si.commandBufferInfoCount   = nCmd;
        si.pCommandBufferInfos      = cmds.data();
        si.signalSemaphoreInfoCount = nSignal;
        si.pSignalSemaphoreInfos    = signals.data();

        const VkResult vr = vkQueueSubmit2(q.queue, 1, &si, VK_NULL_HANDLE);
        if (vr == VK_ERROR_DEVICE_LOST)
            Engine::Log::Critical("[RHI/Vulkan] VK_ERROR_DEVICE_LOST during Submit");
        return FromVkResult(vr);
    }

    Result VulkanDevice::BeginFrame()
    {
        const uint64_t frame = frameIndex_.load(std::memory_order_relaxed);
        if (frame < framesInFlight_)
            return Result::Ok;

        // Wait for the frame that last used this slot (frame - framesInFlight) on every queue it touched.
        const uint32_t slot = GetFrameSlot();
        std::array<VkSemaphore, static_cast<size_t>(QueueType::Count)> sems{};
        std::array<uint64_t, static_cast<size_t>(QueueType::Count)> vals{};
        uint32_t n = 0;
        for (size_t i = 0; i < queues_.size(); ++i)
        {
            if (slotWait_[slot][i] == 0)
                continue;
            sems[n] = queues_[i].timeline;
            vals[n] = slotWait_[slot][i];
            ++n;
        }
        if (n)
        {
            VkSemaphoreWaitInfo wi = {};
            wi.sType               = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
            wi.semaphoreCount      = n;
            wi.pSemaphores         = sems.data();
            wi.pValues             = vals.data();
            if (const VkResult vr = vkWaitSemaphores(device_, &wi, ~0ull); vr != VK_SUCCESS)
                return FromVkResult(vr);
        }

        // Everything destroyed during frames <= (frame - framesInFlight) is now unreachable by the GPU.
        ReleaseRetired(frame - framesInFlight_);
        return Result::Ok;
    }

    Result VulkanDevice::EndFrame()
    {
        frameIndex_.fetch_add(1, std::memory_order_relaxed);
        return Result::Ok;
    }

    void VulkanDevice::WaitIdle()
    {
        if (!device_)
            return;
        // vkDeviceWaitIdle needs every queue externally synchronised: lock each distinct mutex.
        std::set<std::mutex *> unique;
        for (auto &q: queues_)
            unique.insert(q.mutex);
        for (auto *m: unique)
            m->lock();
        const VkResult vr = vkDeviceWaitIdle(device_);
        for (auto *m: unique)
            m->unlock();
        if (vr == VK_ERROR_DEVICE_LOST)
            Engine::Log::Critical("[RHI/Vulkan] VK_ERROR_DEVICE_LOST during WaitIdle");
    }

    void VulkanDevice::WaitQueueIdle(QueueType queue)
    {
        QueueState &q = queues_[QI(queue)];
        std::lock_guard lock(*q.mutex);
        vkQueueWaitIdle(q.queue);
    }

    // ================================================================ one-shot upload / readback
    template<typename F>
    Result VulkanDevice::OneShot(F &&record)
    {
        QueueState &q = queues_[QI(QueueType::Graphics)];

        VkCommandPool pool = VK_NULL_HANDLE;
        VkFence fence      = VK_NULL_HANDLE;
        auto cleanup       = [&]
        {
            if (fence)
                vkDestroyFence(device_, fence, nullptr);
            if (pool)
                vkDestroyCommandPool(device_, pool, nullptr); // also frees its command buffer
        };

        VkCommandPoolCreateInfo pi = {};
        pi.sType                   = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pi.flags                   = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pi.queueFamilyIndex        = q.family;
        if (const VkResult vr = vkCreateCommandPool(device_, &pi, nullptr, &pool); vr != VK_SUCCESS)
            return FromVkResult(vr);

        VkCommandBufferAllocateInfo ai = {};
        ai.sType                       = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        ai.commandPool                 = pool;
        ai.level                       = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount          = 1;
        VkCommandBuffer cmd            = VK_NULL_HANDLE;
        if (const VkResult vr = vkAllocateCommandBuffers(device_, &ai, &cmd); vr != VK_SUCCESS)
        {
            cleanup();
            return FromVkResult(vr);
        }

        VkCommandBufferBeginInfo bi = {};
        bi.sType                    = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags                    = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &bi);
        record(cmd);
        vkEndCommandBuffer(cmd);

        VkFenceCreateInfo fi = {};
        fi.sType             = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        if (const VkResult vr = vkCreateFence(device_, &fi, nullptr, &fence); vr != VK_SUCCESS)
        {
            cleanup();
            return FromVkResult(vr);
        }

        VkCommandBufferSubmitInfo cbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, nullptr, cmd, 0};
        VkSubmitInfo2 si              = {};
        si.sType                      = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        si.commandBufferInfoCount     = 1;
        si.pCommandBufferInfos        = &cbi;

        VkResult vr;
        {
            std::lock_guard lock(*q.mutex);
            vr = vkQueueSubmit2(q.queue, 1, &si, fence);
        }
        if (vr == VK_SUCCESS)
            vr = vkWaitForFences(device_, 1, &fence, VK_TRUE, ~0ull);

        cleanup();
        return FromVkResult(vr);
    }

    Result VulkanDevice::UploadBuffer(RhiBuffer dst, uint64_t dstOffset, std::span<const std::byte> data)
    {
        const auto *d = buffers_.Get(dst);
        if (!d)
            return Result::InvalidHandle;
        if (data.empty())
            return Result::Ok;
        if (dstOffset + data.size() > d->size)
            return Result::InvalidDescription;

        if (d->mapped)
        {
            std::memcpy(d->mapped + dstOffset, data.data(), data.size());
            vmaFlushAllocation(allocator_, d->alloc, dstOffset, data.size());
            return Result::Ok;
        }
        if (!HasFlag(d->usage, BufferUsageFlags::TransferDst))
            return Result::InvalidState;

        VkBufferCreateInfo bi      = {};
        bi.sType                   = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size                    = data.size();
        bi.usage                   = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        VmaAllocationCreateInfo ai = {};
        ai.usage                   = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
        ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;

        VkBuffer staging         = VK_NULL_HANDLE;
        VmaAllocation stageAlloc = nullptr;
        VmaAllocationInfo info   = {};
        if (const VkResult vr = vmaCreateBuffer(allocator_, &bi, &ai, &staging, &stageAlloc, &info); vr != VK_SUCCESS)
            return FromVkResult(vr);

        std::memcpy(info.pMappedData, data.data(), data.size());
        vmaFlushAllocation(allocator_, stageAlloc, 0, data.size());

        VkBuffer target = d->buffer;
        const Result r  = OneShot(
                [&](VkCommandBuffer cmd)
                {
                    const VkBufferCopy region{0, dstOffset, data.size()};
                    vkCmdCopyBuffer(cmd, staging, target, 1, &region);
                });
        vmaDestroyBuffer(allocator_, staging, stageAlloc); // OneShot waited on a fence: safe to free now
        return r;
    }

    Result VulkanDevice::UploadImage(RhiImage dst, const BufferImageCopy &region, std::span<const std::byte> data,
                                     ResourceState finalState)
    {
        const auto *img = images_.Get(dst);
        if (!img)
            return Result::InvalidHandle;
        if (data.empty())
            return Result::InvalidDescription;
        if (region.bufferRowPitch != 0)
            return Result::InvalidDescription; // only tightly packed rows for now
        if (!HasFlag(img->desc.usage, ImageUsageFlags::TransferDst))
            return Result::InvalidState;
        if (region.mip >= img->desc.mipLevels || region.baseLayer + region.layerCount > img->desc.arrayLayers)
            return Result::InvalidDescription;

        const ImageDesc &id  = img->desc;
        Engine::Ui32Vec3 ext = region.imageExtent;
        if (ext.x == 0 || ext.y == 0 || ext.z == 0)
            ext = {std::max(1u, id.extent.x >> region.mip), std::max(1u, id.extent.y >> region.mip),
                   std::max(1u, id.extent.z >> region.mip)};

        VkBufferCreateInfo bi      = {};
        bi.sType                   = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size                    = data.size();
        bi.usage                   = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        VmaAllocationCreateInfo ai = {};
        ai.usage                   = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
        ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;

        VkBuffer staging         = VK_NULL_HANDLE;
        VmaAllocation stageAlloc = nullptr;
        VmaAllocationInfo info   = {};
        if (const VkResult vr = vmaCreateBuffer(allocator_, &bi, &ai, &staging, &stageAlloc, &info); vr != VK_SUCCESS)
            return FromVkResult(vr);
        std::memcpy(info.pMappedData, data.data(), data.size());
        vmaFlushAllocation(allocator_, stageAlloc, 0, data.size());

        const StateInfo finalInfo       = ToVk(finalState, true);
        VkImage target                  = img->image;
        const VkImageAspectFlags aspect = FullAspectOf(id.format);

        const Result r = OneShot(
                [&](VkCommandBuffer cmd)
                {
                    const VkImageSubresourceRange range{aspect, region.mip, 1, region.baseLayer, region.layerCount};

                    // Undefined -> TransferDst: discards the previous contents of this subresource range.
                    VkImageMemoryBarrier2 toDst = {};
                    toDst.sType                 = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                    toDst.srcStageMask          = VK_PIPELINE_STAGE_2_NONE;
                    toDst.dstStageMask          = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                    toDst.dstAccessMask         = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                    toDst.oldLayout             = VK_IMAGE_LAYOUT_UNDEFINED;
                    toDst.newLayout             = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                    toDst.srcQueueFamilyIndex   = VK_QUEUE_FAMILY_IGNORED;
                    toDst.dstQueueFamilyIndex   = VK_QUEUE_FAMILY_IGNORED;
                    toDst.image                 = target;
                    toDst.subresourceRange      = range;
                    VkDependencyInfo dep        = {};
                    dep.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                    dep.imageMemoryBarrierCount = 1;
                    dep.pImageMemoryBarriers    = &toDst;
                    vkCmdPipelineBarrier2(cmd, &dep);

                    VkBufferImageCopy copy = {};
                    copy.bufferOffset      = region.bufferOffset;
                    copy.imageSubresource  = {aspect & ~VK_IMAGE_ASPECT_STENCIL_BIT, region.mip, region.baseLayer,
                                              region.layerCount};
                    copy.imageOffset       = {static_cast<int32_t>(region.imageOffset.x),
                                              static_cast<int32_t>(region.imageOffset.y),
                                              static_cast<int32_t>(region.imageOffset.z)};
                    copy.imageExtent       = {ext.x, ext.y, ext.z};
                    vkCmdCopyBufferToImage(cmd, staging, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

                    VkImageMemoryBarrier2 toFinal = toDst;
                    toFinal.srcStageMask          = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                    toFinal.srcAccessMask         = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                    toFinal.dstStageMask  = finalInfo.stages ? finalInfo.stages : VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
                    toFinal.dstAccessMask = finalInfo.access;
                    toFinal.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                    toFinal.newLayout =
                            finalInfo.layout != VK_IMAGE_LAYOUT_UNDEFINED ? finalInfo.layout : VK_IMAGE_LAYOUT_GENERAL;
                    dep.pImageMemoryBarriers = &toFinal;
                    vkCmdPipelineBarrier2(cmd, &dep);
                });
        vmaDestroyBuffer(allocator_, staging, stageAlloc);
        return r;
    }

    Result VulkanDevice::ReadbackBuffer(RhiBuffer src, uint64_t srcOffset, std::span<std::byte> out)
    {
        const auto *s = buffers_.Get(src);
        if (!s)
            return Result::InvalidHandle;
        if (out.empty())
            return Result::Ok;
        if (srcOffset + out.size() > s->size)
            return Result::InvalidDescription;

        // Host-visible: the caller guarantees the GPU is done with it (fence wait). No hidden sync here.
        if (s->mapped)
        {
            vmaInvalidateAllocation(allocator_, s->alloc, srcOffset, out.size());
            std::memcpy(out.data(), s->mapped + srcOffset, out.size());
            return Result::Ok;
        }
        if (!HasFlag(s->usage, BufferUsageFlags::TransferSrc))
            return Result::InvalidState;

        VkBufferCreateInfo bi      = {};
        bi.sType                   = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size                    = out.size();
        bi.usage                   = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VmaAllocationCreateInfo ai = {};
        ai.usage                   = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
        ai.flags                   = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;

        VkBuffer staging         = VK_NULL_HANDLE;
        VmaAllocation stageAlloc = nullptr;
        VmaAllocationInfo info   = {};
        if (const VkResult vr = vmaCreateBuffer(allocator_, &bi, &ai, &staging, &stageAlloc, &info); vr != VK_SUCCESS)
            return FromVkResult(vr);

        VkBuffer source = s->buffer;
        Result r        = OneShot(
                [&](VkCommandBuffer cmd)
                {
                    const VkBufferCopy region{srcOffset, 0, out.size()};
                    vkCmdCopyBuffer(cmd, source, staging, 1, &region);
                });
        if (Succeeded(r))
        {
            vmaInvalidateAllocation(allocator_, stageAlloc, 0, out.size());
            std::memcpy(out.data(), info.pMappedData, out.size());
        }
        vmaDestroyBuffer(allocator_, staging, stageAlloc);
        return r;
    }

    // ================================================================ debug
    void VulkanDevice::SetDebugName(RhiBuffer h, const char *name)
    {
        if (const auto *s = buffers_.Get(h))
            SetObjectName(VK_OBJECT_TYPE_BUFFER, ToU64(s->buffer), name);
    }

    void VulkanDevice::SetDebugName(RhiImage h, const char *name)
    {
        if (const auto *s = images_.Get(h))
            SetObjectName(VK_OBJECT_TYPE_IMAGE, ToU64(s->image), name);
    }

    // Bind layouts/groups, pipelines, shader reflection access and the pipeline cache: VulkanDevicePipelines.cpp

} // namespace SF::RHI::Vulkan
