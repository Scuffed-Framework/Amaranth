#include "VulkanCommandList.hpp"

#include <algorithm>
#include <array>

#include <Rendering/RenderSystem.hpp> // Log

#include "VulkanConvert.hpp"
#include "VulkanDevice.hpp"

namespace SF::RHI::Vulkan
{
    namespace
    {
        constexpr size_t QI(QueueType q) { return static_cast<size_t>(q); }
        constexpr size_t kChunk       = 32; // barriers per vkCmdPipelineBarrier2
        constexpr size_t kMaxRegions  = 16; // copy regions per vkCmdCopy* call
        constexpr size_t kMaxVertexBuffers = 16;

        // Always-on cheap validation: a recording-state mistake is a programmer error we want to see immediately.
#define RHI_REQUIRE_RECORDING()                                                                                      \
    if (!recording_)                                                                                                 \
    {                                                                                                                \
        Engine::Log::Error("[RHI/Vulkan] {}: command list is not recording", __func__);                              \
        return;                                                                                                      \
    }

        VkExtent3D MipExtent(const ImageDesc &d, uint32_t mip)
        {
            return {std::max(1u, d.extent.x >> mip), std::max(1u, d.extent.y >> mip), std::max(1u, d.extent.z >> mip)};
        }

        VkBufferImageCopy ConvertCopy(const BufferImageCopy &r, const ImageDesc &d)
        {
            Extent3D ext = r.imageExtent;
            if (ext.x == 0 || ext.y == 0 || ext.z == 0)
            {
                const VkExtent3D m = MipExtent(d, r.mip);
                ext                = {m.width, m.height, m.depth};
            }
            VkBufferImageCopy c = {};
            c.bufferOffset      = r.bufferOffset;
            c.bufferRowLength   = RowLengthFromPitch(d.format, r.bufferRowPitch);
            c.bufferImageHeight = 0;
            c.imageSubresource  = {AspectOf(d.format), r.mip, r.baseLayer, r.layerCount};
            c.imageOffset       = {static_cast<int32_t>(r.imageOffset.x), static_cast<int32_t>(r.imageOffset.y),
                                   static_cast<int32_t>(r.imageOffset.z)};
            c.imageExtent       = {ext.x, ext.y, ext.z};
            return c;
        }
    } // namespace

    // ================================================================ lifetime
    VulkanCommandList::VulkanCommandList(VulkanDevice &device, VkCommandBuffer cmd, QueueType queue) :
        dev_(device), cmd_(cmd), queue_(queue)
    {
    }

    Result VulkanCommandList::Begin()
    {
        VkCommandBufferBeginInfo bi = {};
        bi.sType                    = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags                    = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        const VkResult vr           = vkBeginCommandBuffer(cmd_, &bi);
        recording_                  = vr == VK_SUCCESS;
        layout_                     = VK_NULL_HANDLE;
        inRendering_                = false;
        return FromVkResult(vr);
    }

    Result VulkanCommandList::End()
    {
        if (inRendering_)
        {
            Engine::Log::Error("[RHI/Vulkan] End() called inside BeginRendering/EndRendering; closing the pass");
            vkCmdEndRendering(cmd_);
            inRendering_ = false;
        }
        recording_ = false;
        return FromVkResult(vkEndCommandBuffer(cmd_));
    }

    // ================================================================ barriers
    void VulkanCommandList::Barrier(std::span<const ImageBarrier> images, std::span<const BufferBarrier> buffers,
                                    std::span<const MemoryBarrier> memory)
    {
        RHI_REQUIRE_RECORDING();

        std::array<VkImageMemoryBarrier2, kChunk> ib{};
        std::array<VkBufferMemoryBarrier2, kChunk> bb{};
        VkMemoryBarrier2 mb = {};
        mb.sType            = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
        uint32_t ni = 0, nb = 0;
        bool hasMemory = false;

        auto emit = [&]
        {
            VkDependencyInfo dep         = {};
            dep.sType                    = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            dep.imageMemoryBarrierCount  = ni;
            dep.pImageMemoryBarriers     = ib.data();
            dep.bufferMemoryBarrierCount = nb;
            dep.pBufferMemoryBarriers    = bb.data();
            dep.memoryBarrierCount       = hasMemory ? 1u : 0u;
            dep.pMemoryBarriers          = &mb;
            vkCmdPipelineBarrier2(cmd_, &dep);
            ni = nb   = 0;
            hasMemory = false;
            mb.srcStageMask = mb.dstStageMask = 0;
            mb.srcAccessMask = mb.dstAccessMask = 0;
        };

        for (const MemoryBarrier &m: memory)
        {
            const StateInfo s = ToVk(m.before, false);
            const StateInfo d = ToVk(m.after, false);
            mb.srcStageMask |= s.stages;
            mb.srcAccessMask |= s.access;
            mb.dstStageMask |= d.stages;
            mb.dstAccessMask |= d.access;
            hasMemory = true;
        }

        for (const ImageBarrier &b: images)
        {
            const auto *img = dev_.images_.Get(b.image);
            if (!img)
            {
                Engine::Log::Error("[RHI/Vulkan] Barrier: stale or null image handle, barrier skipped");
                continue;
            }
            const StateInfo s = ToVk(b.before, true);
            StateInfo d       = ToVk(b.after, true);
            if (d.layout == VK_IMAGE_LAYOUT_UNDEFINED)
            {
                if (b.after == ResourceState::Undefined)
                {
                    Engine::Log::Error("[RHI/Vulkan] Barrier: 'after' state may not be Undefined, barrier skipped");
                    continue;
                }
                d.layout = VK_IMAGE_LAYOUT_GENERAL; // buffer-style state used on an image
            }

            VkImageMemoryBarrier2 v = {};
            v.sType                 = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            v.srcStageMask          = s.stages;
            v.srcAccessMask         = s.access;
            v.dstStageMask          = d.stages;
            v.dstAccessMask         = d.access;
            v.oldLayout             = s.layout;
            v.newLayout             = d.layout;
            v.srcQueueFamilyIndex   = VK_QUEUE_FAMILY_IGNORED;
            v.dstQueueFamilyIndex   = VK_QUEUE_FAMILY_IGNORED;
            if (b.srcQueue != b.dstQueue)
            {
                const uint32_t sf = dev_.queues_[QI(b.srcQueue)].family;
                const uint32_t df = dev_.queues_[QI(b.dstQueue)].family;
                if (sf != df)
                {
                    v.srcQueueFamilyIndex = sf;
                    v.dstQueueFamilyIndex = df;
                }
            }
            v.image            = img->image;
            v.subresourceRange = {FullAspectOf(img->desc.format), b.range.baseMip,
                                  b.range.mipCount == ~0u ? VK_REMAINING_MIP_LEVELS : b.range.mipCount,
                                  b.range.baseLayer,
                                  b.range.layerCount == ~0u ? VK_REMAINING_ARRAY_LAYERS : b.range.layerCount};
            ib[ni++]           = v;
            if (ni == kChunk)
                emit();
        }

        for (const BufferBarrier &b: buffers)
        {
            const auto *buf = dev_.buffers_.Get(b.buffer);
            if (!buf)
            {
                Engine::Log::Error("[RHI/Vulkan] Barrier: stale or null buffer handle, barrier skipped");
                continue;
            }
            const StateInfo s = ToVk(b.before, false);
            const StateInfo d = ToVk(b.after, false);

            VkBufferMemoryBarrier2 v = {};
            v.sType                  = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
            v.srcStageMask           = s.stages;
            v.srcAccessMask          = s.access;
            v.dstStageMask           = d.stages;
            v.dstAccessMask          = d.access;
            v.srcQueueFamilyIndex    = VK_QUEUE_FAMILY_IGNORED;
            v.dstQueueFamilyIndex    = VK_QUEUE_FAMILY_IGNORED;
            if (b.srcQueue != b.dstQueue)
            {
                const uint32_t sf = dev_.queues_[QI(b.srcQueue)].family;
                const uint32_t df = dev_.queues_[QI(b.dstQueue)].family;
                if (sf != df)
                {
                    v.srcQueueFamilyIndex = sf;
                    v.dstQueueFamilyIndex = df;
                }
            }
            v.buffer = buf->buffer;
            v.offset = b.offset;
            v.size   = b.size == ~0ull ? VK_WHOLE_SIZE : b.size;
            bb[nb++] = v;
            if (nb == kChunk)
                emit();
        }

        if (ni || nb || hasMemory)
            emit();
    }

    // ================================================================ rendering
    void VulkanCommandList::BeginRendering(const RenderingInfo &info)
    {
        RHI_REQUIRE_RECORDING();
        if (inRendering_)
        {
            Engine::Log::Error("[RHI/Vulkan] BeginRendering while already rendering");
            return;
        }

        std::array<VkRenderingAttachmentInfo, kMaxColorAttachments> color{};
        const uint32_t colorCount = std::min<uint32_t>(info.colorCount, kMaxColorAttachments);

        auto fill = [&](const RenderAttachment &a, bool depth, VkRenderingAttachmentInfo &out) -> bool
        {
            const auto *view = dev_.views_.Get(a.view);
            if (!view)
            {
                Engine::Log::Error("[RHI/Vulkan] BeginRendering: stale or null attachment view");
                return false;
            }
            const auto *img = dev_.images_.Get(view->image);
            if (!img)
                return false;

            const StateInfo st = ToVk(a.state, true);
            out                = {};
            out.sType          = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            out.imageView      = view->view;
            out.imageLayout    = st.layout;
            out.loadOp         = ToVk(a.load);
            out.storeOp        = ToVk(a.store);
            if (depth)
            {
                out.clearValue.depthStencil = {a.clearDepthStencil.depth, a.clearDepthStencil.stencil};
            } else
            {
                out.clearValue.color = {{a.clearColor.r, a.clearColor.g, a.clearColor.b, a.clearColor.a}};
            }

            if (a.resolveView)
            {
                if (const auto *rv = dev_.views_.Get(a.resolveView))
                {
                    out.resolveImageView   = rv->view;
                    out.resolveImageLayout = st.layout;
                    const bool integer     = img->desc.format == ImageFormat::R32Uint;
                    out.resolveMode        = (depth || integer) ? VK_RESOLVE_MODE_SAMPLE_ZERO_BIT
                                                                : VK_RESOLVE_MODE_AVERAGE_BIT;
                }
            }
            return true;
        };

        for (uint32_t i = 0; i < colorCount; ++i)
            if (!fill(info.color[i], false, color[i]))
                return;

        VkRenderingAttachmentInfo depthAtt = {};
        VkRenderingAttachmentInfo stencilAtt = {};
        bool hasStencil                      = false;
        if (info.hasDepthStencil)
        {
            if (!fill(info.depthStencil, true, depthAtt))
                return;
            const auto *view = dev_.views_.Get(info.depthStencil.view);
            const auto *img  = dev_.images_.Get(view->image);
            hasStencil       = HasStencil(img->desc.format);
            if (hasStencil)
                stencilAtt = depthAtt;
        }

        VkRenderingInfo ri      = {};
        ri.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
        ri.renderArea           = {{info.area.x, info.area.y}, {info.area.width, info.area.height}};
        ri.layerCount           = info.layerCount;
        ri.viewMask             = info.viewMask;
        ri.colorAttachmentCount = colorCount;
        ri.pColorAttachments    = color.data();
        ri.pDepthAttachment     = info.hasDepthStencil ? &depthAtt : nullptr;
        ri.pStencilAttachment   = hasStencil ? &stencilAtt : nullptr;

        if (info.debugName)
            BeginDebugGroup(info.debugName, 0.4f, 0.6f, 1.f);
        vkCmdBeginRendering(cmd_, &ri);
        inRendering_ = true;
    }

    void VulkanCommandList::EndRendering()
    {
        RHI_REQUIRE_RECORDING();
        if (!inRendering_)
        {
            Engine::Log::Error("[RHI/Vulkan] EndRendering without BeginRendering");
            return;
        }
        vkCmdEndRendering(cmd_);
        inRendering_ = false;
    }

    // ================================================================ state
    void VulkanCommandList::BindGraphicsPipeline(RhiPipeline pipeline)
    {
        RHI_REQUIRE_RECORDING();
        const auto *p = dev_.pipelines_.Get(pipeline);
        if (!p)
        {
            Engine::Log::Error("[RHI/Vulkan] BindGraphicsPipeline: stale or null pipeline");
            return;
        }
        vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, p->pipeline);
        layout_    = p->layout;
        bindPoint_ = VK_PIPELINE_BIND_POINT_GRAPHICS;
    }

    void VulkanCommandList::BindComputePipeline(RhiPipeline pipeline)
    {
        RHI_REQUIRE_RECORDING();
        const auto *p = dev_.pipelines_.Get(pipeline);
        if (!p)
        {
            Engine::Log::Error("[RHI/Vulkan] BindComputePipeline: stale or null pipeline");
            return;
        }
        vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_COMPUTE, p->pipeline);
        layout_    = p->layout;
        bindPoint_ = VK_PIPELINE_BIND_POINT_COMPUTE;
    }

    void VulkanCommandList::BindGroup(uint32_t set, RhiBindGroup group, std::span<const uint32_t> dynamicOffsets)
    {
        RHI_REQUIRE_RECORDING();
        const auto *g = dev_.bindGroups_.Get(group);
        if (!g || layout_ == VK_NULL_HANDLE)
        {
            Engine::Log::Error("[RHI/Vulkan] BindGroup: stale group or no pipeline bound");
            return;
        }
        vkCmdBindDescriptorSets(cmd_, bindPoint_, layout_, set, 1, &g->set,
                                static_cast<uint32_t>(dynamicOffsets.size()), dynamicOffsets.data());
    }

    void VulkanCommandList::PushConstants(ShaderStage stages, uint32_t offset, std::span<const std::byte> data)
    {
        RHI_REQUIRE_RECORDING();
        if (layout_ == VK_NULL_HANDLE)
        {
            Engine::Log::Error("[RHI/Vulkan] PushConstants: no pipeline bound");
            return;
        }
        vkCmdPushConstants(cmd_, layout_, ToVk(stages), offset, static_cast<uint32_t>(data.size()), data.data());
    }

    void VulkanCommandList::SetViewport(const Viewport &v)
    {
        RHI_REQUIRE_RECORDING();
        // Passed through unchanged. Y-flip policy (negative-height viewport vs. flipped projection) is decided by
        // the renderer so that Vulkan and D3D12 agree on clip space; see notes in the RHI design doc.
        const VkViewport vp{v.x, v.y, v.width, v.height, v.minDepth, v.maxDepth};
        vkCmdSetViewport(cmd_, 0, 1, &vp);
    }

    void VulkanCommandList::SetScissor(const Rect2D &s)
    {
        RHI_REQUIRE_RECORDING();
        const VkRect2D r{{s.x, s.y}, {s.width, s.height}};
        vkCmdSetScissor(cmd_, 0, 1, &r);
    }

    void VulkanCommandList::SetDepthBias(float constant, float clamp, float slope)
    {
        RHI_REQUIRE_RECORDING();
        vkCmdSetDepthBias(cmd_, constant, clamp, slope);
    }

    void VulkanCommandList::BindVertexBuffers(uint32_t first, std::span<const RhiBuffer> buffers,
                                              std::span<const uint64_t> offsets)
    {
        RHI_REQUIRE_RECORDING();
        if (buffers.size() > kMaxVertexBuffers)
        {
            Engine::Log::Error("[RHI/Vulkan] BindVertexBuffers: more than {} buffers", kMaxVertexBuffers);
            return;
        }
        std::array<VkBuffer, kMaxVertexBuffers> vb{};
        std::array<VkDeviceSize, kMaxVertexBuffers> vo{};
        for (size_t i = 0; i < buffers.size(); ++i)
        {
            const auto *b = dev_.buffers_.Get(buffers[i]);
            if (!b)
            {
                Engine::Log::Error("[RHI/Vulkan] BindVertexBuffers: stale or null buffer at slot {}", i);
                return;
            }
            vb[i] = b->buffer;
            vo[i] = i < offsets.size() ? offsets[i] : 0;
        }
        vkCmdBindVertexBuffers(cmd_, first, static_cast<uint32_t>(buffers.size()), vb.data(), vo.data());
    }

    void VulkanCommandList::BindIndexBuffer(RhiBuffer buffer, uint64_t offset, IndexType type)
    {
        RHI_REQUIRE_RECORDING();
        const auto *b = dev_.buffers_.Get(buffer);
        if (!b)
        {
            Engine::Log::Error("[RHI/Vulkan] BindIndexBuffer: stale or null buffer");
            return;
        }
        vkCmdBindIndexBuffer(cmd_, b->buffer, offset, ToVk(type));
    }

    // ================================================================ draw / dispatch
    void VulkanCommandList::Draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex,
                                 uint32_t firstInstance)
    {
        RHI_REQUIRE_RECORDING();
        vkCmdDraw(cmd_, vertexCount, instanceCount, firstVertex, firstInstance);
    }

    void VulkanCommandList::DrawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex,
                                        int32_t vertexOffset, uint32_t firstInstance)
    {
        RHI_REQUIRE_RECORDING();
        vkCmdDrawIndexed(cmd_, indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
    }

    void VulkanCommandList::DrawIndirect(RhiBuffer args, uint64_t offset, uint32_t drawCount, uint32_t stride)
    {
        RHI_REQUIRE_RECORDING();
        const auto *b = dev_.buffers_.Get(args);
        if (!b)
            return;
        if (drawCount > 1 && !dev_.features_.multiDrawIndirect)
        {
            Engine::Log::Error("[RHI/Vulkan] DrawIndirect: multiDrawIndirect is not enabled on this device");
            return;
        }
        vkCmdDrawIndirect(cmd_, b->buffer, offset, drawCount, stride);
    }

    void VulkanCommandList::DrawIndexedIndirect(RhiBuffer args, uint64_t offset, uint32_t drawCount, uint32_t stride)
    {
        RHI_REQUIRE_RECORDING();
        const auto *b = dev_.buffers_.Get(args);
        if (!b)
            return;
        if (drawCount > 1 && !dev_.features_.multiDrawIndirect)
        {
            Engine::Log::Error("[RHI/Vulkan] DrawIndexedIndirect: multiDrawIndirect is not enabled on this device");
            return;
        }
        vkCmdDrawIndexedIndirect(cmd_, b->buffer, offset, drawCount, stride);
    }

    void VulkanCommandList::DrawIndexedIndirectCount(RhiBuffer args, uint64_t offset, RhiBuffer countBuffer,
                                                     uint64_t countOffset, uint32_t maxDraws, uint32_t stride)
    {
        RHI_REQUIRE_RECORDING();
        if (!dev_.features_.drawIndirectCount)
        {
            Engine::Log::Error("[RHI/Vulkan] DrawIndexedIndirectCount: drawIndirectCount is not enabled");
            return;
        }
        const auto *a = dev_.buffers_.Get(args);
        const auto *c = dev_.buffers_.Get(countBuffer);
        if (!a || !c)
            return;
        vkCmdDrawIndexedIndirectCount(cmd_, a->buffer, offset, c->buffer, countOffset, maxDraws, stride);
    }

    void VulkanCommandList::Dispatch(uint32_t x, uint32_t y, uint32_t z)
    {
        RHI_REQUIRE_RECORDING();
        vkCmdDispatch(cmd_, x, y, z);
    }

    void VulkanCommandList::DispatchIndirect(RhiBuffer args, uint64_t offset)
    {
        RHI_REQUIRE_RECORDING();
        if (const auto *b = dev_.buffers_.Get(args))
            vkCmdDispatchIndirect(cmd_, b->buffer, offset);
    }

    void VulkanCommandList::DispatchMesh(uint32_t x, uint32_t y, uint32_t z)
    {
        RHI_REQUIRE_RECORDING();
        if (!dev_.features_.meshShader || !vkCmdDrawMeshTasksEXT)
        {
            Engine::Log::Error("[RHI/Vulkan] DispatchMesh: mesh shaders are not enabled on this device");
            return;
        }
        vkCmdDrawMeshTasksEXT(cmd_, x, y, z);
    }

    // ================================================================ copies
    void VulkanCommandList::CopyBuffer(RhiBuffer src, RhiBuffer dst, std::span<const BufferCopy> regions)
    {
        RHI_REQUIRE_RECORDING();
        const auto *s = dev_.buffers_.Get(src);
        const auto *d = dev_.buffers_.Get(dst);
        if (!s || !d)
        {
            Engine::Log::Error("[RHI/Vulkan] CopyBuffer: stale or null buffer");
            return;
        }
        for (size_t base = 0; base < regions.size(); base += kMaxRegions)
        {
            std::array<VkBufferCopy, kMaxRegions> r{};
            const size_t n = std::min(kMaxRegions, regions.size() - base);
            for (size_t i = 0; i < n; ++i)
                r[i] = {regions[base + i].srcOffset, regions[base + i].dstOffset, regions[base + i].size};
            vkCmdCopyBuffer(cmd_, s->buffer, d->buffer, static_cast<uint32_t>(n), r.data());
        }
    }

    void VulkanCommandList::CopyBufferToImage(RhiBuffer src, RhiImage dst, std::span<const BufferImageCopy> regions)
    {
        RHI_REQUIRE_RECORDING();
        const auto *s = dev_.buffers_.Get(src);
        const auto *d = dev_.images_.Get(dst);
        if (!s || !d)
        {
            Engine::Log::Error("[RHI/Vulkan] CopyBufferToImage: stale or null handle");
            return;
        }
        for (size_t base = 0; base < regions.size(); base += kMaxRegions)
        {
            std::array<VkBufferImageCopy, kMaxRegions> r{};
            const size_t n = std::min(kMaxRegions, regions.size() - base);
            for (size_t i = 0; i < n; ++i)
                r[i] = ConvertCopy(regions[base + i], d->desc);
            vkCmdCopyBufferToImage(cmd_, s->buffer, d->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                   static_cast<uint32_t>(n), r.data());
        }
    }

    void VulkanCommandList::CopyImageToBuffer(RhiImage src, RhiBuffer dst, std::span<const BufferImageCopy> regions)
    {
        RHI_REQUIRE_RECORDING();
        const auto *s = dev_.images_.Get(src);
        const auto *d = dev_.buffers_.Get(dst);
        if (!s || !d)
        {
            Engine::Log::Error("[RHI/Vulkan] CopyImageToBuffer: stale or null handle");
            return;
        }
        for (size_t base = 0; base < regions.size(); base += kMaxRegions)
        {
            std::array<VkBufferImageCopy, kMaxRegions> r{};
            const size_t n = std::min(kMaxRegions, regions.size() - base);
            for (size_t i = 0; i < n; ++i)
                r[i] = ConvertCopy(regions[base + i], s->desc);
            vkCmdCopyImageToBuffer(cmd_, s->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, d->buffer,
                                   static_cast<uint32_t>(n), r.data());
        }
    }

    void VulkanCommandList::CopyImage(RhiImage src, RhiImage dst, std::span<const ImageCopy> regions)
    {
        RHI_REQUIRE_RECORDING();
        const auto *s = dev_.images_.Get(src);
        const auto *d = dev_.images_.Get(dst);
        if (!s || !d)
        {
            Engine::Log::Error("[RHI/Vulkan] CopyImage: stale or null image");
            return;
        }
        const VkImageAspectFlags sa = FullAspectOf(s->desc.format);
        const VkImageAspectFlags da = FullAspectOf(d->desc.format);
        for (size_t base = 0; base < regions.size(); base += kMaxRegions)
        {
            std::array<VkImageCopy, kMaxRegions> r{};
            const size_t n = std::min(kMaxRegions, regions.size() - base);
            for (size_t i = 0; i < n; ++i)
            {
                const ImageCopy &c = regions[base + i];
                r[i].srcSubresource = {sa, c.srcMip, c.srcLayer, c.layerCount};
                r[i].srcOffset      = {static_cast<int32_t>(c.srcOffset.x), static_cast<int32_t>(c.srcOffset.y),
                                       static_cast<int32_t>(c.srcOffset.z)};
                r[i].dstSubresource = {da, c.dstMip, c.dstLayer, c.layerCount};
                r[i].dstOffset      = {static_cast<int32_t>(c.dstOffset.x), static_cast<int32_t>(c.dstOffset.y),
                                       static_cast<int32_t>(c.dstOffset.z)};
                r[i].extent         = {c.extent.x, c.extent.y, c.extent.z};
            }
            vkCmdCopyImage(cmd_, s->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, d->image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, static_cast<uint32_t>(n), r.data());
        }
    }

    void VulkanCommandList::BlitImage(RhiImage src, RhiImage dst, std::span<const ImageBlit> regions)
    {
        RHI_REQUIRE_RECORDING();
        const auto *s = dev_.images_.Get(src);
        const auto *d = dev_.images_.Get(dst);
        if (!s || !d)
        {
            Engine::Log::Error("[RHI/Vulkan] BlitImage: stale or null image");
            return;
        }
        const VkImageAspectFlags sa = AspectOf(s->desc.format);
        const VkImageAspectFlags da = AspectOf(d->desc.format);
        // One vkCmdBlitImage per filter run; regions are few, so keep it simple.
        for (const ImageBlit &b: regions)
        {
            VkImageBlit v          = {};
            v.srcSubresource       = {sa, b.srcMip, b.srcLayer, b.layerCount};
            v.srcOffsets[0]        = {static_cast<int32_t>(b.srcMin.x), static_cast<int32_t>(b.srcMin.y),
                                      static_cast<int32_t>(b.srcMin.z)};
            v.srcOffsets[1]        = {static_cast<int32_t>(b.srcMax.x), static_cast<int32_t>(b.srcMax.y),
                                      static_cast<int32_t>(b.srcMax.z)};
            v.dstSubresource       = {da, b.dstMip, b.dstLayer, b.layerCount};
            v.dstOffsets[0]        = {static_cast<int32_t>(b.dstMin.x), static_cast<int32_t>(b.dstMin.y),
                                      static_cast<int32_t>(b.dstMin.z)};
            v.dstOffsets[1]        = {static_cast<int32_t>(b.dstMax.x), static_cast<int32_t>(b.dstMax.y),
                                      static_cast<int32_t>(b.dstMax.z)};
            vkCmdBlitImage(cmd_, s->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, d->image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &v, ToVk(b.filter));
        }
    }

    void VulkanCommandList::ResolveImage(RhiImage src, RhiImage dst)
    {
        RHI_REQUIRE_RECORDING();
        const auto *s = dev_.images_.Get(src);
        const auto *d = dev_.images_.Get(dst);
        if (!s || !d)
        {
            Engine::Log::Error("[RHI/Vulkan] ResolveImage: stale or null image");
            return;
        }
        VkImageResolve r = {};
        r.srcSubresource = {FullAspectOf(s->desc.format), 0, 0, s->desc.arrayLayers};
        r.dstSubresource = {FullAspectOf(d->desc.format), 0, 0, d->desc.arrayLayers};
        r.extent         = MipExtent(s->desc, 0);
        vkCmdResolveImage(cmd_, s->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, d->image,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
    }

    void VulkanCommandList::FillBuffer(RhiBuffer dst, uint64_t offset, uint64_t size, uint32_t value)
    {
        RHI_REQUIRE_RECORDING();
        if (const auto *b = dev_.buffers_.Get(dst))
            vkCmdFillBuffer(cmd_, b->buffer, offset, size == ~0ull ? VK_WHOLE_SIZE : size, value);
    }

    void VulkanCommandList::GenerateMips(RhiImage image)
    {
        RHI_REQUIRE_RECORDING();
        const auto *img = dev_.images_.Get(image);
        if (!img)
        {
            Engine::Log::Error("[RHI/Vulkan] GenerateMips: stale or null image");
            return;
        }
        const ImageDesc &d = img->desc;

        auto mipToSrc = [&](uint32_t mip)
        {
            VkImageMemoryBarrier2 b = {};
            b.sType                 = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            b.srcStageMask          = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
            b.srcAccessMask         = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            b.dstStageMask          = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
            b.dstAccessMask         = VK_ACCESS_2_TRANSFER_READ_BIT;
            b.oldLayout             = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            b.newLayout             = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            b.srcQueueFamilyIndex   = VK_QUEUE_FAMILY_IGNORED;
            b.dstQueueFamilyIndex   = VK_QUEUE_FAMILY_IGNORED;
            b.image                 = img->image;
            b.subresourceRange      = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 1, 0, d.arrayLayers};
            VkDependencyInfo dep    = {};
            dep.sType               = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            dep.imageMemoryBarrierCount = 1;
            dep.pImageMemoryBarriers    = &b;
            vkCmdPipelineBarrier2(cmd_, &dep);
        };

        for (uint32_t i = 1; i < d.mipLevels; ++i)
        {
            mipToSrc(i - 1);
            const VkExtent3D se = MipExtent(d, i - 1);
            const VkExtent3D de = MipExtent(d, i);

            VkImageBlit blit    = {};
            blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i - 1, 0, d.arrayLayers};
            blit.srcOffsets[1]  = {static_cast<int32_t>(se.width), static_cast<int32_t>(se.height),
                                   static_cast<int32_t>(se.depth)};
            blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i, 0, d.arrayLayers};
            blit.dstOffsets[1]  = {static_cast<int32_t>(de.width), static_cast<int32_t>(de.height),
                                   static_cast<int32_t>(de.depth)};
            vkCmdBlitImage(cmd_, img->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, img->image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        }
        mipToSrc(d.mipLevels - 1);
    }

    // ================================================================ queries / debug
    void VulkanCommandList::ResetQueries(RhiQueryPool pool, uint32_t first, uint32_t count)
    {
        RHI_REQUIRE_RECORDING();
        if (const auto *p = dev_.queryPools_.Get(pool))
            vkCmdResetQueryPool(cmd_, p->pool, first, count);
    }

    void VulkanCommandList::WriteTimestamp(RhiQueryPool pool, uint32_t index)
    {
        RHI_REQUIRE_RECORDING();
        if (const auto *p = dev_.queryPools_.Get(pool))
            vkCmdWriteTimestamp2(cmd_, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, p->pool, index);
    }

    void VulkanCommandList::BeginDebugGroup(const char *name, float r, float g, float b)
    {
        if (!dev_.debugLabels_ || !vkCmdBeginDebugUtilsLabelEXT || !name)
            return;
        VkDebugUtilsLabelEXT l = {};
        l.sType                = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
        l.pLabelName           = name;
        l.color[0] = r, l.color[1] = g, l.color[2] = b, l.color[3] = 1.f;
        vkCmdBeginDebugUtilsLabelEXT(cmd_, &l);
    }

    void VulkanCommandList::EndDebugGroup()
    {
        if (dev_.debugLabels_ && vkCmdEndDebugUtilsLabelEXT)
            vkCmdEndDebugUtilsLabelEXT(cmd_);
    }

    void VulkanCommandList::InsertDebugMarker(const char *name, float r, float g, float b)
    {
        if (!dev_.debugLabels_ || !vkCmdInsertDebugUtilsLabelEXT || !name)
            return;
        VkDebugUtilsLabelEXT l = {};
        l.sType                = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
        l.pLabelName           = name;
        l.color[0] = r, l.color[1] = g, l.color[2] = b, l.color[3] = 1.f;
        vkCmdInsertDebugUtilsLabelEXT(cmd_, &l);
    }

    // ================================================================================================
    // VulkanDevice side: per-thread command pools, query pools, runtime teardown
    // ================================================================================================
    VulkanDevice::ThreadContext &VulkanDevice::GetThreadContext()
    {
        thread_local uint64_t cachedDeviceId = 0;
        thread_local ThreadContext *cached   = nullptr;
        if (cachedDeviceId == deviceId_ && cached)
            return *cached;

        auto ctx           = std::make_unique<ThreadContext>();
        ThreadContext *raw = ctx.get();
        {
            std::lock_guard lock(threadMutex_);
            threadContexts_.push_back(std::move(ctx));
        }
        cachedDeviceId = deviceId_;
        cached         = raw;
        return *raw;
    }

    // Lists are valid until the same frame slot comes around again (BeginFrame has waited on its work by then).
    // Call BeginFrame() before acquiring lists for a frame.
    Expected<CommandList *> VulkanDevice::AcquireCommandList(QueueType queue)
    {
        ThreadContext &ctx = GetThreadContext();
        const uint32_t slot  = GetFrameSlot();
        const uint64_t frame = frameIndex_.load(std::memory_order_relaxed);
        auto &pq             = ctx.q[slot][QI(queue)];

        if (!pq.pool)
        {
            VkCommandPoolCreateInfo pi = {};
            pi.sType                   = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            pi.queueFamilyIndex        = queues_[QI(queue)].family;
            if (const VkResult vr = vkCreateCommandPool(device_, &pi, nullptr, &pq.pool); vr != VK_SUCCESS)
                return std::unexpected(FromVkResult(vr));
        }

        if (pq.stamp != frame)
        {
            // First acquire from this thread/slot/queue this frame: the previous use of the slot has retired.
            vkResetCommandPool(device_, pq.pool, 0);
            pq.next  = 0;
            pq.stamp = frame;
        }

        if (pq.next == pq.lists.size())
        {
            VkCommandBufferAllocateInfo ai = {};
            ai.sType                       = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            ai.commandPool                 = pq.pool;
            ai.level                       = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            ai.commandBufferCount          = 1;
            VkCommandBuffer cmd            = VK_NULL_HANDLE;
            if (const VkResult vr = vkAllocateCommandBuffers(device_, &ai, &cmd); vr != VK_SUCCESS)
                return std::unexpected(FromVkResult(vr));
            pq.lists.push_back(std::make_unique<VulkanCommandList>(*this, cmd, queue));
        }
        return pq.lists[pq.next++].get();
    }

    // ---------------------------------------------------------------- query pools
    Expected<RhiQueryPool> VulkanDevice::CreateQueryPool(const QueryPoolDesc &desc)
    {
        if (desc.count == 0)
            return std::unexpected(Result::InvalidDescription);

        VkQueryPoolCreateInfo ci = {};
        ci.sType                 = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        ci.queryCount            = desc.count;
        switch (desc.type)
        {
            case QueryType::Timestamp:
                if (!features_.timestampQueries)
                    return std::unexpected(Result::UnsupportedFeature);
                ci.queryType = VK_QUERY_TYPE_TIMESTAMP;
                break;
            case QueryType::Occlusion:
                ci.queryType = VK_QUERY_TYPE_OCCLUSION;
                break;
            case QueryType::PipelineStatistics:
                return std::unexpected(Result::UnsupportedFeature); // pipelineStatisticsQuery not enabled yet
        }

        QueryPoolSlot slot;
        slot.type  = desc.type;
        slot.count = desc.count;
        if (const VkResult vr = vkCreateQueryPool(device_, &ci, nullptr, &slot.pool); vr != VK_SUCCESS)
            return std::unexpected(FromVkResult(vr));

        const VkQueryPool native = slot.pool;
        const RhiQueryPool h     = queryPools_.Acquire(std::move(slot));
        if (!h)
        {
            vkDestroyQueryPool(device_, native, nullptr);
            return std::unexpected(Result::OutOfHostMemory);
        }
        return h;
    }

    void VulkanDevice::Destroy(RhiQueryPool h)
    {
        if (auto s = queryPools_.Release(h))
            Retire({Retired::Kind::QueryPool, 0, reinterpret_cast<uint64_t>(s->pool), nullptr, 0});
    }

    Result VulkanDevice::ReadTimestamps(RhiQueryPool pool, uint32_t first, std::span<uint64_t> out)
    {
        const auto *p = queryPools_.Get(pool);
        if (!p)
            return Result::InvalidHandle;
        if (out.empty())
            return Result::Ok;
        if (first + out.size() > p->count)
            return Result::InvalidDescription;

        // No WAIT flag: the caller reads results for frames whose fence has completed.
        const VkResult vr = vkGetQueryPoolResults(device_, p->pool, first, static_cast<uint32_t>(out.size()),
                                                  out.size_bytes(), out.data(), sizeof(uint64_t),
                                                  VK_QUERY_RESULT_64_BIT);
        return vr == VK_NOT_READY ? Result::NotReady : FromVkResult(vr);
    }

    // ---------------------------------------------------------------- teardown (device is idle)
    void VulkanDevice::ShutdownRuntimeObjects()
    {
        std::vector<RhiSwapchain> swapchains;
        swapchains_.ForEachLive([&](auto h, const SwapchainSlot &) { swapchains.push_back(h); });
        for (const RhiSwapchain h: swapchains)
            Destroy(h);

        std::vector<RhiQueryPool> pools;
        queryPools_.ForEachLive([&](auto h, const QueryPoolSlot &) { pools.push_back(h); });
        for (const RhiQueryPool h: pools)
            if (auto s = queryPools_.Release(h))
                vkDestroyQueryPool(device_, s->pool, nullptr);

        {
            std::lock_guard lock(threadMutex_);
            for (auto &ctx: threadContexts_)
                for (auto &perSlot: ctx->q)
                    for (auto &pq: perSlot)
                    {
                        pq.lists.clear();
                        if (pq.pool)
                            vkDestroyCommandPool(device_, pq.pool, nullptr);
                        pq.pool = VK_NULL_HANDLE;
                    }
            threadContexts_.clear();
        }
    }

} // namespace SF::RHI::Vulkan
