#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "CommandList.hpp"
#include "Descs.hpp"
#include "Result.hpp"
#include "ShaderReflection.hpp"
#include "Types.hpp"

namespace Amaranth::RHI
{
    enum class GpuVendor : uint8_t
    {
        Unknown,
        Nvidia,
        Amd,
        Intel,
        Apple,
        Qualcomm,
        Microsoft /*WARP*/
    };
    enum class AdapterType : uint8_t
    {
        Unknown,
        Discrete,
        Integrated,
        Virtual,
        Cpu
    };

    struct AdapterInfo
    {
        std::string name;
        GpuVendor vendor  = GpuVendor::Unknown;
        AdapterType type  = AdapterType::Unknown;
        uint32_t vendorId = 0, deviceId = 0;
        uint64_t dedicatedVideoMemory = 0;
        uint64_t sharedSystemMemory   = 0;
        uint32_t driverVersion        = 0;
        uint32_t apiVersion           = 0;       // VK_API_VERSION / D3D_FEATURE_LEVEL; informational
        uint32_t index                = 0;       // stable per-enumeration index, fed back into DeviceDesc
        void *nativeHandle            = nullptr; // VkPhysicalDevice / IDXGIAdapter1*
    };

    // Everything is capability-driven: query, never assume.
    struct DeviceFeatures
    {
        // Core modern baseline (required for Vulkan backend; reported for completeness)
        bool dynamicRendering    = false;
        bool synchronization2    = false; // D3D12: enhanced barriers
        bool timelineFences      = false;
        bool bufferDeviceAddress = false;

        // Bindless
        bool descriptorIndexing    = false;
        bool bindlessSampledImages = false;
        bool bindlessStorageImages = false;
        bool bindlessBuffers       = false;
        bool descriptorHeap        = false; // VK_EXT_descriptor_heap; D3D12 always true
        bool descriptorBuffer      = false;

        // GPU-driven
        bool multiDrawIndirect         = false;
        bool drawIndirectCount         = false;
        bool drawIndirectFirstInstance = false;
        bool meshShader                = false;
        bool taskShader                = false;
        bool deviceGeneratedCommands   = false; // ExecuteIndirect on D3D12

        // Pipeline stages
        bool tessellation       = false;
        bool geometryShader     = false;
        bool conservativeRaster = false;
        bool fillModeNonSolid   = false;
        bool wideLines          = false;
        bool depthClamp         = false;
        bool depthBiasClamp     = false;
        bool independentBlend   = false; // different blend state per colour attachment
        bool pipelineStatistics = false;

        // Ray tracing
        bool accelerationStructure = false;
        bool rayTracingPipeline    = false;
        bool rayQuery              = false;

        // Rate / format
        bool variableRateShading      = false;
        bool variableRateShadingTier2 = false; // attachment-based
        bool shaderFloat16            = false;
        bool shaderInt16              = false;
        bool shaderInt64              = false;
        bool shaderFloat64            = false;
        bool int64Atomics             = false;
        bool samplerAnisotropy        = false;
        bool textureCompressionBC     = false;

        // Queues / presentation
        bool asyncCompute      = false; // dedicated compute queue family
        bool dedicatedTransfer = false;
        bool hdrOutput         = false; // at least one surface reports HDR10 / scRGB
        bool timestampQueries  = false;
        bool memoryBudgetQuery = false;
    };

    struct DeviceLimits
    {
        uint32_t maxImageDimension1D = 0, maxImageDimension2D = 0, maxImageDimension3D = 0, maxImageDimensionCube = 0;
        uint32_t maxImageArrayLayers = 0;
        uint32_t maxColorAttachments = 0;
        uint32_t maxFramebufferWidth = 0, maxFramebufferHeight = 0;
        uint32_t maxBindGroups         = 0;
        uint32_t maxPushConstantSize   = 0; // D3D12: root constants budget
        uint64_t maxUniformBufferRange = 0, maxStorageBufferRange = 0;
        uint32_t minUniformBufferOffsetAlignment = 0, minStorageBufferOffsetAlignment = 0;
        uint32_t optimalBufferCopyOffsetAlignment = 0, optimalBufferCopyRowPitchAlignment = 0;
        uint32_t maxComputeWorkGroupSize[3]  = {};
        uint32_t maxComputeWorkGroupCount[3] = {};
        uint32_t maxComputeSharedMemory      = 0;
        uint32_t maxTessellationPatchSize    = 0;
        float maxSamplerAnisotropy           = 0.f;
        uint32_t sampleCounts                = 0; // bitmask of supported MSAA counts (1|2|4|8...)
        uint32_t maxBindlessSampledImages = 0, maxBindlessStorageImages = 0, maxBindlessBuffers = 0,
                 maxBindlessSamplers = 0;
        float timestampPeriodNs      = 0.f; // ns per tick
        uint32_t maxFramesInFlight   = 0;
    };

    struct DeviceDesc
    {
        Backend backend          = Backend::Vulkan;
        uint32_t adapterIndex    = ~0u;   // ~0 = pick best (discrete, most VRAM, required features present)
        bool enableValidation    = false; // VK validation layers / D3D12 debug layer
        bool enableGpuValidation = false; // D3D12 GPU-based validation / VK GPU-assisted
        bool enableDebugLabels   = true;
        uint32_t framesInFlight  = 2; // driven by cvar at the engine layer; RHI clamps to [1, limits.maxFramesInFlight]
        void *nativeWindowForSurfaceCheck = nullptr; // lets the backend verify present support during adapter pick
        const char *applicationName       = "A Very Cool Game";
        // If set, the pipeline cache is loaded from this file at startup and written back at shutdown / on
        // SavePipelineCache(). A stale or driver-mismatched file is ignored by the driver.
        const char *pipelineCachePath = nullptr;
    };

    struct MemoryBudget
    {
        uint64_t deviceLocalUsage = 0, deviceLocalBudget = 0;
        uint64_t hostVisibleUsage = 0, hostVisibleBudget = 0;
    };

    struct DeviceStats
    {
        uint32_t liveBuffers = 0, liveImages = 0, livePipelines = 0, liveBindGroups = 0;
        uint32_t pendingDestructions = 0;
        uint64_t frameIndex          = 0;
    };

    // ---------------------------------------------------------------- Device
    // Thread-safety: Create*/Destroy* are thread-safe. Handles are validated (index + generation) in debug and
    // validation builds; release builds only bounds-check. Destroy* is DEFERRED: the resource is retired once the
    // frame/fence that last used it has completed (see BeginFrame). Never wait on the GPU inside Destroy.
    class Device
    {
    public:
        virtual ~Device() = default;

        // ---- identity / capability
        [[nodiscard]] virtual Backend GetBackend() const                                           = 0;
        [[nodiscard]] virtual const AdapterInfo &GetAdapter() const                                = 0;
        [[nodiscard]] virtual const DeviceFeatures &GetFeatures() const                            = 0;
        [[nodiscard]] virtual const DeviceLimits &GetLimits() const                                = 0;
        [[nodiscard]] virtual bool SupportsFormat(ImageFormat format, ImageUsageFlags usage) const = 0;
        [[nodiscard]] virtual uint32_t GetFramesInFlight() const                                   = 0;
        [[nodiscard]] virtual MemoryBudget QueryMemoryBudget() const                               = 0;
        [[nodiscard]] virtual DeviceStats GetStats() const                                         = 0;

        // ---- resources (batched creation: pass spans to amortise locking/allocation)
        virtual Expected<RhiBuffer> CreateBuffer(const BufferDesc &desc,
                                                 std::span<const std::byte> initialData = {})  = 0;
        virtual Expected<RhiImage> CreateImage(const ImageDesc &desc)                          = 0;
        virtual Expected<RhiImageView> CreateImageView(const ImageViewDesc &desc)              = 0;
        virtual Expected<RhiSampler> CreateSampler(const SamplerDesc &desc)                    = 0;
        virtual Expected<RhiShader> CreateShader(const ShaderDesc &desc)                       = 0;
        virtual Expected<RhiBindLayout> CreateBindLayout(const BindLayoutDesc &desc)           = 0;
        virtual Expected<RhiBindGroup> CreateBindGroup(const BindGroupDesc &desc)              = 0;
        virtual Expected<RhiPipeline> CreateGraphicsPipeline(const GraphicsPipelineDesc &desc) = 0;
        virtual Expected<RhiPipeline> CreateComputePipeline(const ComputePipelineDesc &desc)   = 0;
        virtual Expected<RhiFence> CreateFence(uint64_t initialValue = 0)                      = 0;
        virtual Expected<RhiQueryPool> CreateQueryPool(const QueryPoolDesc &desc)              = 0;

        // Deferred destruction. Null/stale handles are ignored in release, asserted in validation builds.
        virtual void Destroy(RhiBuffer h)     = 0;
        virtual void Destroy(RhiImage h)      = 0;
        virtual void Destroy(RhiImageView h)  = 0;
        virtual void Destroy(RhiSampler h)    = 0;
        virtual void Destroy(RhiShader h)     = 0;
        virtual void Destroy(RhiBindLayout h) = 0;
        virtual void Destroy(RhiBindGroup h)  = 0;
        virtual void Destroy(RhiPipeline h)   = 0;
        virtual void Destroy(RhiFence h)      = 0;
        virtual void Destroy(RhiQueryPool h)  = 0;

        // Update an existing bind group (UpdateAfterBind / bindless slot writes).
        virtual Result UpdateBindGroup(RhiBindGroup group, std::span<const BindGroupEntry> entries) = 0;

        // Reflection captured when the shader was created; nullptr for a stale handle. `valid == false` means the
        // backend could not reflect it (pipeline validation is then skipped for that shader).
        [[nodiscard]] virtual const ShaderReflection *GetShaderReflection(RhiShader shader) const = 0;

        // Persist the pipeline cache now (also done automatically at shutdown if a path was configured).
        virtual Result SavePipelineCache(const char *path = nullptr) = 0;

        // ---- memory access
        // Persistently mapped for Upload/Readback/Dynamic buffers; nullptr for DeviceLocal.
        [[nodiscard]] virtual std::byte *GetMappedPointer(RhiBuffer buffer)                              = 0;
        virtual void FlushMappedRange(RhiBuffer buffer, uint64_t offset = 0, uint64_t size = ~0ull)      = 0;
        virtual void InvalidateMappedRange(RhiBuffer buffer, uint64_t offset = 0, uint64_t size = ~0ull) = 0;
        [[nodiscard]] virtual uint64_t GetBufferDeviceAddress(RhiBuffer buffer) const                    = 0;
        [[nodiscard]] virtual uint64_t GetBufferSize(RhiBuffer buffer) const                             = 0;
        [[nodiscard]] virtual const ImageDesc *GetImageDesc(RhiImage image) const                        = 0;

        // Blocking one-shot helpers (staging ring behind the scenes). For loading, not per-frame work.
        virtual Result UploadBuffer(RhiBuffer dst, uint64_t dstOffset, std::span<const std::byte> data) = 0;
        virtual Result UploadImage(RhiImage dst, const BufferImageCopy &region, std::span<const std::byte> data,
                                   ResourceState finalState = ResourceState::ShaderResource)            = 0;
        virtual Result ReadbackBuffer(RhiBuffer src, uint64_t srcOffset, std::span<std::byte> out)      = 0;

        // Records `record` into a transient command list on `queue`, submits it and blocks until it completes.
        // For loading/tooling paths (layout transitions, mip generation, readbacks); never per frame.
        // Thread-safe: each call uses its own transient pool.
        virtual Result ExecuteImmediate(QueueType queue, const std::function<void(CommandList &)> &record) = 0;

        // ---- commands / sync
        // Lists come from a per-(thread, queue, frame-in-flight) pool; valid until the frame's fence retires.
        virtual Expected<CommandList *> AcquireCommandList(QueueType queue = QueueType::Graphics) = 0;
        virtual Result Submit(const SubmitInfo &info)                                             = 0;

        virtual Result WaitFence(RhiFence fence, uint64_t value, uint64_t timeoutNs = ~0ull) = 0;
        virtual Result GetFenceValue(RhiFence fence, uint64_t &outValue)                     = 0;
        virtual void WaitIdle()                                                              = 0;
        virtual void WaitQueueIdle(QueueType queue)                                          = 0;

        // Frame lifecycle: BeginFrame waits for frame slot (N - framesInFlight), retires its deferred
        // destructions and resets its command pools. EndFrame advances the frame index.
        virtual Result BeginFrame()                          = 0;
        virtual Result EndFrame()                            = 0;
        [[nodiscard]] virtual uint32_t GetFrameSlot() const  = 0; // [0, framesInFlight)
        [[nodiscard]] virtual uint64_t GetFrameIndex() const = 0; // monotonic

        // ---- swapchain
        virtual Expected<RhiSwapchain> CreateSwapchain(const SwapchainDesc &desc)        = 0;
        virtual void Destroy(RhiSwapchain h)                                             = 0;
        virtual Result ResizeSwapchain(RhiSwapchain sc, uint32_t width, uint32_t height) = 0;
        // SwapchainOutOfDate => caller resizes and retries; not fatal.
        virtual Result AcquireNextImage(RhiSwapchain sc, SwapchainImage &out) = 0;
        // Waits on the last Submit of the frame internally; no binary semaphore leaks into the public API.
        virtual Result Present(RhiSwapchain sc)                                     = 0;
        [[nodiscard]] virtual ImageFormat GetSwapchainFormat(RhiSwapchain sc) const = 0;
        [[nodiscard]] virtual bool IsSwapchainHdr(RhiSwapchain sc) const            = 0;

        // ---- profiling / debug
        virtual Result ReadTimestamps(RhiQueryPool pool, uint32_t first, std::span<uint64_t> out) = 0;
        virtual void SetDebugName(RhiBuffer h, const char *name)                                  = 0;
        virtual void SetDebugName(RhiImage h, const char *name)                                   = 0;

        // ---- backend escape hatches (null/zero if wrong backend). Vulkan: VkInstance/VkDevice/VkQueue/VkImage...
        [[nodiscard]] virtual void *GetNativeInstance() const                      = 0;
        [[nodiscard]] virtual void *GetNativeDevice() const                        = 0;
        [[nodiscard]] virtual void *GetNativePhysicalDevice() const                = 0;
        [[nodiscard]] virtual void *GetNativeQueue(QueueType queue) const          = 0;
        [[nodiscard]] virtual uint64_t GetNativeImage(RhiImage image) const        = 0;
        [[nodiscard]] virtual uint64_t GetNativeImageView(RhiImageView view) const = 0;
        [[nodiscard]] virtual uint64_t GetNativeBuffer(RhiBuffer buffer) const     = 0;
        [[nodiscard]] virtual uint64_t GetNativeSampler(RhiSampler sampler) const  = 0;
    };

    // ---------------------------------------------------------------- Factory
    // Backends register themselves; unavailable backends return BackendUnavailable.
    [[nodiscard]] std::vector<AdapterInfo> EnumerateAdapters(Backend backend);
    [[nodiscard]] bool IsBackendAvailable(Backend backend);
    [[nodiscard]] Expected<std::unique_ptr<Device>> CreateDevice(const DeviceDesc &desc);

    // The engine's primary device. Set once by the renderer after CreateDevice(); engine-level resource wrappers
    // (Image, Buffer, ...) use it so they don't have to thread a Device& through every constructor.
    void SetMainDevice(Device *device);
    [[nodiscard]] Device &MainDevice(); // asserts that SetMainDevice() was called
    [[nodiscard]] bool HasMainDevice();

} // namespace Amaranth::RHI
