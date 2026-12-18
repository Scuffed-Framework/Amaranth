#pragma once
#ifndef VK_NO_PROTOTYPES
    #define VK_NO_PROTOTYPES
#endif
#include <vk_mem_alloc.h>
#include <volk.h>

#ifdef None
    #undef None
#endif

#include <array>
#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <Rendering/RHI/Device.hpp>
#include <Rendering/RHI/HandlePool.hpp>

#include "VulkanCommandList.hpp"
#include "VulkanContext.hpp"

namespace Amaranth::RHI::Vulkan
{
    /**
     * Vulkan implementation of Amaranth::RHI::Device.
     *
     * Implemented: adapter/feature/limit reporting, buffers, images, views, samplers, SPIR-V shader modules with
     * reflection, bind layouts/groups (descriptor pools, update-after-bind, variable-count bindless arrays),
     * graphics (incl. tessellation) and compute pipelines with a persistent pipeline cache, timeline fences,
     * generational handles, deferred destruction, frames in flight, per-thread command pools, swapchain,
     * queue submission, one-shot upload/readback, query pools.
     *
     * Ownership: the device owns a VulkanContext (instance, physical device, logical device) and the VMA allocator.
     * The legacy Engine::Instance / PhysicalDevice / LogicalDevice classes are not used by the RHI.
     */
    class VulkanDevice final : public Device
    {
    public:
        static Expected<std::unique_ptr<VulkanDevice>> Create(const DeviceDesc &desc);
        ~VulkanDevice() override;

        VulkanDevice(const VulkanDevice &)            = delete;
        VulkanDevice &operator=(const VulkanDevice &) = delete;

        // ---- identity / capability
        [[nodiscard]] Backend GetBackend() const override { return Backend::Vulkan; }
        [[nodiscard]] const AdapterInfo &GetAdapter() const override { return adapter_; }
        [[nodiscard]] const DeviceFeatures &GetFeatures() const override { return features_; }
        [[nodiscard]] const DeviceLimits &GetLimits() const override { return limits_; }
        [[nodiscard]] bool SupportsFormat(ImageFormat format, ImageUsageFlags usage) const override;
        [[nodiscard]] uint32_t GetFramesInFlight() const override { return framesInFlight_; }
        [[nodiscard]] MemoryBudget QueryMemoryBudget() const override;
        [[nodiscard]] DeviceStats GetStats() const override;

        // ---- resources
        Expected<RhiBuffer> CreateBuffer(const BufferDesc &desc, std::span<const std::byte> initialData) override;
        Expected<RhiImage> CreateImage(const ImageDesc &desc) override;
        Expected<RhiImageView> CreateImageView(const ImageViewDesc &desc) override;
        Expected<RhiSampler> CreateSampler(const SamplerDesc &desc) override;
        Expected<RhiShader> CreateShader(const ShaderDesc &desc) override;
        Expected<RhiBindLayout> CreateBindLayout(const BindLayoutDesc &desc) override;
        Expected<RhiBindGroup> CreateBindGroup(const BindGroupDesc &desc) override;
        Expected<RhiPipeline> CreateGraphicsPipeline(const GraphicsPipelineDesc &desc) override;
        Expected<RhiPipeline> CreateComputePipeline(const ComputePipelineDesc &desc) override;
        Expected<RhiFence> CreateFence(uint64_t initialValue) override;
        Expected<RhiQueryPool> CreateQueryPool(const QueryPoolDesc &desc) override;

        void Destroy(RhiBuffer h) override;
        void Destroy(RhiImage h) override;
        void Destroy(RhiImageView h) override;
        void Destroy(RhiSampler h) override;
        void Destroy(RhiShader h) override;
        void Destroy(RhiBindLayout h) override;
        void Destroy(RhiBindGroup h) override;
        void Destroy(RhiPipeline h) override;
        void Destroy(RhiFence h) override;
        void Destroy(RhiQueryPool h) override;
        void Destroy(RhiSwapchain h) override;

        Result UpdateBindGroup(RhiBindGroup group, std::span<const BindGroupEntry> entries) override;
        [[nodiscard]] const ShaderReflection *GetShaderReflection(RhiShader shader) const override;
        Result SavePipelineCache(const char *path) override;

        // ---- memory
        [[nodiscard]] std::byte *GetMappedPointer(RhiBuffer buffer) override;
        void FlushMappedRange(RhiBuffer buffer, uint64_t offset, uint64_t size) override;
        void InvalidateMappedRange(RhiBuffer buffer, uint64_t offset, uint64_t size) override;
        [[nodiscard]] uint64_t GetBufferDeviceAddress(RhiBuffer buffer) const override;
        [[nodiscard]] uint64_t GetBufferSize(RhiBuffer buffer) const override;
        [[nodiscard]] const ImageDesc *GetImageDesc(RhiImage image) const override;

        Result UploadBuffer(RhiBuffer dst, uint64_t dstOffset, std::span<const std::byte> data) override;
        Result UploadImage(RhiImage dst, const BufferImageCopy &region, std::span<const std::byte> data,
                           ResourceState finalState) override;
        Result ReadbackBuffer(RhiBuffer src, uint64_t srcOffset, std::span<std::byte> out) override;
        Result ExecuteImmediate(QueueType queue, const std::function<void(CommandList &)> &record) override;

        // ---- commands / sync
        Expected<CommandList *> AcquireCommandList(QueueType queue) override;
        Result Submit(const SubmitInfo &info) override;
        Result WaitFence(RhiFence fence, uint64_t value, uint64_t timeoutNs) override;
        Result GetFenceValue(RhiFence fence, uint64_t &outValue) override;
        void WaitIdle() override;
        void WaitQueueIdle(QueueType queue) override;

        Result BeginFrame() override;
        Result EndFrame() override;
        [[nodiscard]] uint32_t GetFrameSlot() const override
        {
            return static_cast<uint32_t>(frameIndex_ % framesInFlight_);
        }
        [[nodiscard]] uint64_t GetFrameIndex() const override { return frameIndex_; }

        // ---- swapchain
        Expected<RhiSwapchain> CreateSwapchain(const SwapchainDesc &desc) override;
        Result ResizeSwapchain(RhiSwapchain sc, uint32_t width, uint32_t height) override;
        Result AcquireNextImage(RhiSwapchain sc, SwapchainImage &out) override;
        Result Present(RhiSwapchain sc) override;
        [[nodiscard]] ImageFormat GetSwapchainFormat(RhiSwapchain sc) const override;
        [[nodiscard]] bool IsSwapchainHdr(RhiSwapchain sc) const override;

        // ---- profiling / debug
        Result ReadTimestamps(RhiQueryPool pool, uint32_t first, std::span<uint64_t> out) override;
        void SetDebugName(RhiBuffer h, const char *name) override;
        void SetDebugName(RhiImage h, const char *name) override;

        // ---- native escape hatches
        [[nodiscard]] void *GetNativeInstance() const override { return static_cast<void *>(ctx_->GetInstance()); }
        [[nodiscard]] void *GetNativeDevice() const override { return static_cast<void *>(device_); }
        [[nodiscard]] void *GetNativePhysicalDevice() const override
        {
            return static_cast<void *>(ctx_->GetPhysicalDevice());
        }
        [[nodiscard]] void *GetNativeQueue(QueueType queue) const override
        {
            return static_cast<void *>(queues_[static_cast<size_t>(queue)].queue);
        }
        [[nodiscard]] uint64_t GetNativeImage(RhiImage image) const override;
        [[nodiscard]] uint64_t GetNativeImageView(RhiImageView view) const override;
        [[nodiscard]] uint64_t GetNativeBuffer(RhiBuffer buffer) const override;
        [[nodiscard]] uint64_t GetNativeSampler(RhiSampler sampler) const override;

        // ---- Vulkan-only accessors (for engine code still on raw Vk during migration)
        [[nodiscard]] VkInstance GetVkInstance() const { return ctx_->GetInstance(); }
        [[nodiscard]] VkDevice GetVkDevice() const { return device_; }
        [[nodiscard]] VkPhysicalDevice GetVkPhysicalDevice() const { return ctx_->GetPhysicalDevice(); }
        [[nodiscard]] VmaAllocator GetAllocator() const { return allocator_; }
        [[nodiscard]] VkPipelineCache GetPipelineCache() const { return pipelineCache_; }
        [[nodiscard]] uint32_t GetQueueFamily(QueueType queue) const
        {
            return queues_[static_cast<size_t>(queue)].family;
        }
        [[nodiscard]] const VulkanContext &GetContext() const { return *ctx_; }

    private:
        VulkanDevice() = default;
        friend class VulkanCommandList;
        Result Initialize(const DeviceDesc &desc);
        void QueryCapabilities();
        Result CreateAllocator();
        void Shutdown();
        void ShutdownRuntimeObjects();          // command pools + swapchains; called from Shutdown after WaitIdle
        void ShutdownDescriptorsAndPipelines(); // frees live layouts/groups/pipelines, pools, layout cache

        // ---- native slot payloads (stored in pools; moved out on Destroy and retired later)
        struct BufferSlot
        {
            VkBuffer buffer        = VK_NULL_HANDLE;
            VmaAllocation alloc    = nullptr;
            uint64_t size          = 0;
            BufferUsageFlags usage = BufferUsageFlags::None;
            MemoryUsage memory     = MemoryUsage::DeviceLocal;
            std::byte *mapped      = nullptr;
            uint64_t address       = 0;
        };
        struct ImageSlot
        {
            VkImage image       = VK_NULL_HANDLE;
            VmaAllocation alloc = nullptr; // null => not owned (swapchain image)
            ImageDesc desc{};
        };
        struct ViewSlot
        {
            VkImageView view = VK_NULL_HANDLE;
            RhiImage image{};
        };
        struct SamplerSlot
        {
            VkSampler sampler = VK_NULL_HANDLE;
        };
        struct ShaderSlot
        {
            VkShaderModule module = VK_NULL_HANDLE;
            ShaderStage stage     = ShaderStage::None;
            std::string entry;
            ShaderReflection reflection;
        };
        struct FenceSlot
        {
            VkSemaphore semaphore = VK_NULL_HANDLE; // timeline
        };
        struct BindLayoutSlot
        {
            VkDescriptorSetLayout layout = VK_NULL_HANDLE;
            std::vector<BindLayoutEntry> entries; // authoritative description (validation, writes, pool sizing)
            bool updateAfterBind = false;
            bool variableCount   = false; // last binding is a variable-count array
        };
        struct BindGroupSlot
        {
            VkDescriptorSet set = VK_NULL_HANDLE;
            uint32_t poolIndex  = 0;
            RhiBindLayout layout{};
        };
        struct PipelineSlot
        {
            VkPipeline pipeline           = VK_NULL_HANDLE;
            VkPipelineLayout layout       = VK_NULL_HANDLE; // shared via layoutCache_, not owned by the pipeline
            VkPipelineBindPoint bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        };
        struct QueryPoolSlot
        {
            VkQueryPool pool = VK_NULL_HANDLE;
            QueryType type   = QueryType::Timestamp;
            uint32_t count   = 0;
        };

        struct Retired
        {
            enum class Kind : uint8_t
            {
                Buffer,
                Image,
                ImageView,
                Sampler,
                Shader,
                Semaphore,
                DescriptorSetLayout,
                Pipeline,
                PipelineLayout,
                QueryPool,
                DescriptorSet // native2 = pool index; set memory is reclaimed when the pool drains
            };
            Kind kind;
            uint64_t stamp      = 0; // frame index at destroy time
            uint64_t native     = 0; // VkXxx as integer
            VmaAllocation alloc = nullptr;
            uint64_t native2    = 0;
        };
        void Retire(Retired item);
        void ReleaseRetired(uint64_t upToStamp);
        void DestroyNative(const Retired &item) const;

        // One-shot graphics-queue submission: records via fn, waits on a fence. Loading paths only.
        template<typename F>
        Result OneShot(F &&record);

        void SetObjectName(VkObjectType type, uint64_t handle, const char *name) const;
        Result ValidateImageDesc(const ImageDesc &desc) const;
        Result ValidateBufferDesc(const BufferDesc &desc) const;

        // ---- descriptors / pipelines (VulkanDevicePipelines.cpp)
        struct DescPool
        {
            VkDescriptorPool pool = VK_NULL_HANDLE;
            uint32_t live         = 0; // sets handed out and not yet reclaimed
            uint32_t capacity     = 0; // maxSets
            bool updateAfterBind  = false;
            bool dedicated        = false; // sized for exactly one (bindless) set; destroyed when it drains
        };
        Result AllocateDescriptorSet(const BindLayoutSlot &layout, VkDescriptorSet &outSet, uint32_t &outPool);
        void ReleaseDescriptorSet(uint32_t poolIndex) const;
        Result WriteDescriptors(VkDescriptorSet set, const BindLayoutSlot &layout,
                                std::span<const BindGroupEntry> entries);
        Expected<VkPipelineLayout> GetOrCreatePipelineLayout(const PipelineLayoutDesc &desc);
        Result ValidateShaderAgainstLayout(const ShaderSlot &shader, const PipelineLayoutDesc &layout,
                                           const char *pipelineName) const;
        void LoadPipelineCacheFile(const char *path, std::vector<std::byte> &outData) const;

        // ---- Vulkan objects
        std::unique_ptr<VulkanContext> ctx_;
        VkDevice device_               = VK_NULL_HANDLE;
        VmaAllocator allocator_        = nullptr;
        VkPipelineCache pipelineCache_ = VK_NULL_HANDLE;
        std::string pipelineCachePath_;

        struct QueueState
        {
            VkQueue queue        = VK_NULL_HANDLE;
            uint32_t family      = 0;
            std::mutex *mutex    = nullptr; // shared when two QueueTypes alias one VkQueue
            VkSemaphore timeline = VK_NULL_HANDLE;
            std::atomic<uint64_t> nextValue{0};
        };
        std::array<QueueState, static_cast<size_t>(QueueType::Count)> queues_;
        std::array<std::mutex, static_cast<size_t>(QueueType::Count)> queueMutexes_;

        // ---- reporting
        AdapterInfo adapter_;
        DeviceFeatures features_;
        DeviceLimits limits_;
        bool debugLabels_ = true;
        bool validation_  = false;

        // ---- frames
        uint32_t framesInFlight_ = 2;
        std::atomic<uint64_t> frameIndex_{0};
        static constexpr uint32_t kMaxFramesInFlight = 4;
        // Last timeline value submitted per (frame slot, queue); BeginFrame waits on these.
        std::array<std::array<uint64_t, static_cast<size_t>(QueueType::Count)>, kMaxFramesInFlight> slotWait_{};

        // ---- swapchain + per-thread command pools (defined here because they size arrays by kMaxFramesInFlight)
        struct SwapchainSlot
        {
            VkSurfaceKHR surface       = VK_NULL_HANDLE;
            VkSwapchainKHR swapchain   = VK_NULL_HANDLE;
            VkFormat format            = VK_FORMAT_UNDEFINED;
            VkColorSpaceKHR colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
            VkExtent2D extent{};
            ImageFormat rhiFormat     = ImageFormat::Undefined;
            bool hdr                  = false;
            PresentMode presentMode   = PresentMode::VSync;
            ImageFormat wantedFormat  = ImageFormat::BGRA8Unorm;
            bool wantHdr              = false;
            uint32_t wantedImageCount = 3;
            std::vector<RhiImage> images;
            std::vector<RhiImageView> views;
            std::vector<VkSemaphore> renderDone; // per swapchain image, binary, signalled by Present's submit
            std::array<VkSemaphore, kMaxFramesInFlight> acquire{}; // per frame slot, binary
            uint32_t imageIndex = 0;
            bool acquired       = false;
            bool acquirePending = false; // acquire semaphore signalled but not yet waited on by a submit
        };

        struct PendingAcquire
        {
            VkSemaphore semaphore = VK_NULL_HANDLE;
            RhiSwapchain swapchain{};
        };

        struct ThreadContext
        {
            struct PerQueue
            {
                VkCommandPool pool = VK_NULL_HANDLE;
                std::vector<std::unique_ptr<VulkanCommandList>> lists;
                uint32_t next  = 0;
                uint64_t stamp = ~0ull; // frame index at which the pool was last reset
            };
            // [frame slot][queue]
            std::array<std::array<PerQueue, static_cast<size_t>(QueueType::Count)>, kMaxFramesInFlight> q;
        };
        ThreadContext &GetThreadContext();

        Result BuildSwapchain(SwapchainSlot &s, uint32_t width, uint32_t height);
        void ReleaseSwapchainImages(SwapchainSlot &s); // device must be idle
        void DestroySwapchainNative(SwapchainSlot &s); // device must be idle
        uint32_t AttachPendingAcquires(QueueType queue, VkSemaphoreSubmitInfo *waits, uint32_t count,
                                       uint32_t capacity);
        void DropPendingAcquires(RhiSwapchain sc);

        // ---- pools
        HandlePool<BufferSlot, BufferTag> buffers_;
        HandlePool<ImageSlot, ImageTag> images_;
        HandlePool<ViewSlot, ImageViewTag> views_;
        HandlePool<SamplerSlot, SamplerTag> samplers_;
        HandlePool<ShaderSlot, ShaderTag> shaders_;
        HandlePool<FenceSlot, FenceTag> fences_;
        HandlePool<BindLayoutSlot, BindLayoutTag> bindLayouts_;
        HandlePool<BindGroupSlot, BindGroupTag> bindGroups_;
        HandlePool<PipelineSlot, PipelineTag> pipelines_;
        HandlePool<QueryPoolSlot, QueryPoolTag> queryPools_;
        HandlePool<SwapchainSlot, SwapchainTag> swapchains_;

        // ---- descriptor pools and the pipeline-layout cache
        mutable std::mutex descMutex_;
        mutable std::vector<DescPool> descPools_;
        std::mutex layoutCacheMutex_;
        std::map<std::vector<uint64_t>, VkPipelineLayout> layoutCache_;

        // ---- presentation / command pool state
        std::mutex presentMutex_; // only used if the present queue is not the graphics queue
        std::mutex acquireMutex_;
        std::vector<PendingAcquire> pendingAcquires_;
        uint64_t deviceId_ = 0; // unique per device instance; keys the thread_local ThreadContext cache
        std::mutex threadMutex_;
        std::vector<std::unique_ptr<ThreadContext>> threadContexts_;

        // ---- deferred destruction (ordered by stamp)
        mutable std::mutex retireMutex_;
        std::deque<Retired> retired_;
    };

} // namespace Amaranth::RHI::Vulkan
