#pragma once
#ifndef VK_NO_PROTOTYPES
    #define VK_NO_PROTOTYPES
#endif
#include <volk.h>

#ifdef None
    #undef None
#endif

#include <Rendering/RHI/CommandList.hpp>

namespace Amaranth::RHI::Vulkan
{
    class VulkanDevice;

    /**
     * Recording interface for one VkCommandBuffer. Owned by the device's per-thread/per-frame pools and recycled
     * automatically at the start of the frame slot that reuses it; never destroy one yourself.
     *
     * Image layout conventions for copy/blit/resolve (the RHI has no per-image tracked layout):
     *   source images must be in ResourceState::CopySource, destination images in ResourceState::CopyDest.
     */
    class VulkanCommandList final : public CommandList
    {
    public:
        VulkanCommandList(VulkanDevice &device, VkCommandBuffer cmd, QueueType queue);

        [[nodiscard]] QueueType GetQueueType() const override { return queue_; }

        Result Begin() override;
        Result End() override;

        void Barrier(std::span<const ImageBarrier> images, std::span<const BufferBarrier> buffers,
                     std::span<const MemoryBarrier> memory) override;

        void BeginRendering(const RenderingInfo &info) override;
        void EndRendering() override;

        void BindGraphicsPipeline(RhiPipeline pipeline) override;
        void BindComputePipeline(RhiPipeline pipeline) override;
        void BindGroup(uint32_t set, RhiBindGroup group, std::span<const uint32_t> dynamicOffsets) override;
        void PushConstants(ShaderStage stages, uint32_t offset, std::span<const std::byte> data) override;
        void SetViewport(const Viewport &viewport) override;
        void SetScissor(const Rect2D &scissor) override;
        void SetDepthBias(float constant, float clamp, float slope) override;
        void BindVertexBuffers(uint32_t first, std::span<const RhiBuffer> buffers,
                               std::span<const uint64_t> offsets) override;
        void BindIndexBuffer(RhiBuffer buffer, uint64_t offset, IndexType type) override;

        void Draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance) override;
        void DrawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset,
                         uint32_t firstInstance) override;
        void DrawIndirect(RhiBuffer args, uint64_t offset, uint32_t drawCount, uint32_t stride) override;
        void DrawIndexedIndirect(RhiBuffer args, uint64_t offset, uint32_t drawCount, uint32_t stride) override;
        void DrawIndexedIndirectCount(RhiBuffer args, uint64_t offset, RhiBuffer countBuffer, uint64_t countOffset,
                                      uint32_t maxDraws, uint32_t stride) override;
        void Dispatch(uint32_t x, uint32_t y, uint32_t z) override;
        void DispatchIndirect(RhiBuffer args, uint64_t offset) override;
        void DispatchMesh(uint32_t x, uint32_t y, uint32_t z) override;

        void CopyBuffer(RhiBuffer src, RhiBuffer dst, std::span<const BufferCopy> regions) override;
        void CopyBufferToImage(RhiBuffer src, RhiImage dst, std::span<const BufferImageCopy> regions) override;
        void CopyImageToBuffer(RhiImage src, RhiBuffer dst, std::span<const BufferImageCopy> regions) override;
        void CopyImage(RhiImage src, RhiImage dst, std::span<const ImageCopy> regions) override;
        void BlitImage(RhiImage src, RhiImage dst, std::span<const ImageBlit> regions) override;
        void ResolveImage(RhiImage src, RhiImage dst) override;
        void FillBuffer(RhiBuffer dst, uint64_t offset, uint64_t size, uint32_t value) override;
        /// Precondition: every mip in CopyDest. Postcondition: every mip in CopySource.
        void GenerateMips(RhiImage image) override;

        void ResetQueries(RhiQueryPool pool, uint32_t first, uint32_t count) override;
        void WriteTimestamp(RhiQueryPool pool, uint32_t index) override;
        void BeginDebugGroup(const char *name, float r, float g, float b) override;
        void EndDebugGroup() override;
        void InsertDebugMarker(const char *name, float r, float g, float b) override;

        [[nodiscard]] void *GetNativeHandle() const override { return static_cast<void *>(cmd_); }

    private:
        VulkanDevice &dev_;
        VkCommandBuffer cmd_;
        QueueType queue_;

        // Tracked so BindGroup / PushConstants know which layout and bind point to use.
        VkPipelineLayout layout_       = VK_NULL_HANDLE;
        VkPipelineBindPoint bindPoint_ = VK_PIPELINE_BIND_POINT_GRAPHICS;
        bool recording_                = false;
        bool inRendering_              = false;
    };

} // namespace Amaranth::RHI::Vulkan
