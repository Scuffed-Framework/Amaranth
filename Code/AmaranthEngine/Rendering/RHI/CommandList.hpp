#pragma once
#include <array>
#include <cstddef>
#include <span>

#include "Descs.hpp"

namespace Amaranth::RHI
{
    // ---------------------------------------------------------------- Resource state / barriers
    // Maps to Vulkan sync2 (stage+access+layout) and D3D12 enhanced barriers / legacy resource states.
    // Keep this coarse: the backend derives exact stages/accesses from (state, queue).
    enum class ResourceState : uint32_t
    {
        Undefined                  = 0,
        Common                     = 1 << 0,
        VertexBuffer               = 1 << 1,
        IndexBuffer                = 1 << 2,
        UniformBuffer              = 1 << 3,
        IndirectArgument           = 1 << 4,
        ShaderResource             = 1 << 5, // sampled image / read-only storage, any shader stage
        ShaderResourcePS           = 1 << 6, // fragment only (lets D3D12 pick PIXEL_SHADER_RESOURCE)
        UnorderedAccess            = 1 << 7,
        RenderTarget               = 1 << 8,
        DepthWrite                 = 1 << 9,
        DepthRead                  = 1 << 10,
        CopySource                 = 1 << 11,
        CopyDest                   = 1 << 12,
        ResolveSource              = 1 << 13,
        ResolveDest                = 1 << 14,
        Present                    = 1 << 15,
        AccelerationStructureRead  = 1 << 16,
        AccelerationStructureWrite = 1 << 17,
    };
    template<>
    struct EnableFlags<ResourceState> : std::true_type
    {
    };

    struct ImageSubresource
    {
        uint32_t baseMip = 0, mipCount = ~0u, baseLayer = 0, layerCount = ~0u;
    };

    struct ImageBarrier
    {
        RhiImage image{};
        ResourceState before = ResourceState::Undefined;
        ResourceState after  = ResourceState::Undefined;
        ImageSubresource range{};
        QueueType srcQueue = QueueType::Graphics; // ownership transfer when != dstQueue
        QueueType dstQueue = QueueType::Graphics;
    };

    struct BufferBarrier
    {
        RhiBuffer buffer{};
        ResourceState before = ResourceState::Undefined;
        ResourceState after  = ResourceState::Undefined;
        uint64_t offset = 0, size = ~0ull;
        QueueType srcQueue = QueueType::Graphics;
        QueueType dstQueue = QueueType::Graphics;
    };

    // Global memory barrier (UAV barrier equivalent) for aliasing-free read-after-write on same resource state.
    struct MemoryBarrier
    {
        ResourceState before = ResourceState::UnorderedAccess;
        ResourceState after  = ResourceState::ShaderResource;
    };

    // ---------------------------------------------------------------- Rendering
    enum class LoadOp : uint8_t
    {
        Load,
        Clear,
        DontCare
    };
    enum class StoreOp : uint8_t
    {
        Store,
        DontCare
    };

    struct ClearColor
    {
        float r = 0, g = 0, b = 0, a = 0;
    };
    struct ClearDepthStencil
    {
        float depth     = 1.f;
        uint8_t stencil = 0;
    };

    struct RenderAttachment
    {
        RhiImageView view{};
        ResourceState state = ResourceState::RenderTarget; // state the attachment is in during the pass
        LoadOp load         = LoadOp::Clear;
        StoreOp store       = StoreOp::Store;
        ClearColor clearColor{};
        ClearDepthStencil clearDepthStencil{};
        // MSAA resolve (optional)
        RhiImageView resolveView{};
    };

    struct Rect2D
    {
        int32_t x = 0, y = 0;
        uint32_t width = 0, height = 0;
    };
    struct Viewport
    {
        float x = 0, y = 0, width = 0, height = 0, minDepth = 0.f, maxDepth = 1.f;
    };

    struct RenderingInfo
    {
        Rect2D area{};
        uint32_t layerCount = 1;
        uint32_t viewMask   = 0; // multiview
        std::array<RenderAttachment, kMaxColorAttachments> color{};
        uint32_t colorCount = 0;
        RenderAttachment depthStencil{};
        bool hasDepthStencil  = false;
        const char *debugName = nullptr;
    };

    // ---------------------------------------------------------------- Copies
    struct BufferCopy
    {
        uint64_t srcOffset = 0, dstOffset = 0, size = 0;
    };
    struct BufferImageCopy
    {
        uint64_t bufferOffset   = 0;
        uint32_t bufferRowPitch = 0; // 0 = tightly packed
        uint32_t mip = 0, baseLayer = 0, layerCount = 1;
        Amaranth::Ui32Vec3 imageOffset{0, 0, 0};
        Amaranth::Ui32Vec3 imageExtent{};
    };
    struct ImageCopy
    {
        uint32_t srcMip = 0, srcLayer = 0, dstMip = 0, dstLayer = 0, layerCount = 1;
        Amaranth::Ui32Vec3 srcOffset{0, 0, 0}, dstOffset{0, 0, 0};
        Amaranth::Ui32Vec3 extent{};
    };
    struct ImageBlit
    {
        uint32_t srcMip = 0, dstMip = 0, srcLayer = 0, dstLayer = 0, layerCount = 1;
        Amaranth::Ui32Vec3 srcMin{0, 0, 0}, srcMax{}, dstMin{0, 0, 0}, dstMax{};
        ImageFilter filter = ImageFilter::Linear;
    };

    struct DrawIndirectCommand // matches VkDrawIndirectCommand / D3D12_DRAW_ARGUMENTS layout
    {
        uint32_t vertexCount, instanceCount, firstVertex, firstInstance;
    };
    struct DrawIndexedIndirectCommand
    {
        uint32_t indexCount, instanceCount, firstIndex;
        int32_t vertexOffset;
        uint32_t firstInstance;
    };
    struct DispatchIndirectCommand
    {
        uint32_t x, y, z;
    };

    enum class IndexType : uint8_t
    {
        U16,
        U32
    };

    // ---------------------------------------------------------------- CommandList
    // One list = one thread at a time, bound to one queue type. Acquired from Device, which owns the pools
    // (per-thread, per-frame-in-flight). Recorded lists are submitted in bulk via Device::Submit.
    // Virtual dispatch is per command; final backend classes + LTO devirtualise where the type is known.
    class CommandList
    {
    public:
        virtual ~CommandList() = default;

        [[nodiscard]] virtual QueueType GetQueueType() const = 0;

        virtual Result Begin() = 0;
        virtual Result End()   = 0;

        // Barriers: batch them. One call -> one vkCmdPipelineBarrier2 / one ResourceBarrier(n).
        virtual void Barrier(std::span<const ImageBarrier> images, std::span<const BufferBarrier> buffers = {},
                             std::span<const MemoryBarrier> memory = {}) = 0;

        // Rendering (dynamic rendering on Vulkan 1.3; BeginRenderPass-less OMSetRenderTargets on D3D12)
        virtual void BeginRendering(const RenderingInfo &info) = 0;
        virtual void EndRendering()                            = 0;

        // State
        virtual void BindGraphicsPipeline(RhiPipeline pipeline)                                                 = 0;
        virtual void BindComputePipeline(RhiPipeline pipeline)                                                  = 0;
        virtual void BindGroup(uint32_t set, RhiBindGroup group, std::span<const uint32_t> dynamicOffsets = {}) = 0;
        virtual void PushConstants(ShaderStage stages, uint32_t offset, std::span<const std::byte> data)        = 0;
        virtual void SetViewport(const Viewport &viewport)                                                      = 0;
        virtual void SetScissor(const Rect2D &scissor)                                                          = 0;
        virtual void SetDepthBias(float constant, float clamp, float slope)                                     = 0;
        virtual void BindVertexBuffers(uint32_t first, std::span<const RhiBuffer> buffers,
                                       std::span<const uint64_t> offsets)                                       = 0;
        virtual void BindIndexBuffer(RhiBuffer buffer, uint64_t offset, IndexType type)                         = 0;

        // Draw / dispatch
        virtual void Draw(uint32_t vertexCount, uint32_t instanceCount = 1, uint32_t firstVertex = 0,
                          uint32_t firstInstance = 0)                                                          = 0;
        virtual void DrawIndexed(uint32_t indexCount, uint32_t instanceCount = 1, uint32_t firstIndex = 0,
                                 int32_t vertexOffset = 0, uint32_t firstInstance = 0)                         = 0;
        virtual void DrawIndirect(RhiBuffer args, uint64_t offset, uint32_t drawCount, uint32_t stride)        = 0;
        virtual void DrawIndexedIndirect(RhiBuffer args, uint64_t offset, uint32_t drawCount, uint32_t stride) = 0;
        // Requires DeviceFeatures::drawIndirectCount
        virtual void DrawIndexedIndirectCount(RhiBuffer args, uint64_t offset, RhiBuffer countBuffer,
                                              uint64_t countOffset, uint32_t maxDraws, uint32_t stride) = 0;
        virtual void Dispatch(uint32_t x, uint32_t y, uint32_t z)                                       = 0;
        virtual void DispatchIndirect(RhiBuffer args, uint64_t offset)                                  = 0;
        // Requires DeviceFeatures::meshShader
        virtual void DispatchMesh(uint32_t x, uint32_t y, uint32_t z) = 0;

        // Copies
        virtual void CopyBuffer(RhiBuffer src, RhiBuffer dst, std::span<const BufferCopy> regions)            = 0;
        virtual void CopyBufferToImage(RhiBuffer src, RhiImage dst, std::span<const BufferImageCopy> regions) = 0;
        virtual void CopyImageToBuffer(RhiImage src, RhiBuffer dst, std::span<const BufferImageCopy> regions) = 0;
        virtual void CopyImage(RhiImage src, RhiImage dst, std::span<const ImageCopy> regions)                = 0;
        virtual void BlitImage(RhiImage src, RhiImage dst, std::span<const ImageBlit> regions)                = 0;
        virtual void ResolveImage(RhiImage src, RhiImage dst)                                                 = 0;
        virtual void FillBuffer(RhiBuffer dst, uint64_t offset, uint64_t size, uint32_t value)                = 0;
        // Convenience; barriers handled by caller. Needs TransferSrc|TransferDst + Sampled.
        virtual void GenerateMips(RhiImage image) = 0;

        // Queries / debug
        virtual void ResetQueries(RhiQueryPool pool, uint32_t first, uint32_t count)            = 0;
        virtual void WriteTimestamp(RhiQueryPool pool, uint32_t index)                          = 0;
        virtual void BeginDebugGroup(const char *name, float r = 1, float g = 1, float b = 1)   = 0;
        virtual void EndDebugGroup()                                                            = 0;
        virtual void InsertDebugMarker(const char *name, float r = 1, float g = 1, float b = 1) = 0;

        // Backend escape hatch: VkCommandBuffer* / ID3D12GraphicsCommandList*. Null if wrong backend.
        [[nodiscard]] virtual void *GetNativeHandle() const = 0;
    };

    // ---------------------------------------------------------------- Submission
    // Timeline semantics on both APIs: Vulkan timeline semaphore / D3D12 ID3D12Fence. Binary-only
    // swapchain semaphores are handled inside the backend (Acquire/Present), not exposed.
    struct FenceWait
    {
        RhiFence fence{};
        uint64_t value     = 0;
        ShaderStage stages = ShaderStage::All; // Vulkan wait stage; ignored on D3D12
    };
    struct FenceSignal
    {
        RhiFence fence{};
        uint64_t value = 0;
    };

    struct SubmitInfo
    {
        QueueType queue = QueueType::Graphics;
        std::span<CommandList *const> lists;
        std::span<const FenceWait> waits;
        std::span<const FenceSignal> signals;
    };

} // namespace Amaranth::RHI
