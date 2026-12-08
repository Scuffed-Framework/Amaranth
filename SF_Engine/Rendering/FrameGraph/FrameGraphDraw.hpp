#pragma once

#ifndef VK_NO_PROTOTYPES
    #define VK_NO_PROTOTYPES
#endif

#include <volk.h>

#include <Engine/Log/Log.hpp>

#include <cstdint>
#include <span>
#include <utility>
#include <variant>

namespace SF::Engine
{
    /**
     * Draw variants a pass can submit through PassContext::Submit() / RecordDraw().
     *
     *   Direct / Indexed                      vkCmdDraw / vkCmdDrawIndexed
     *   Indirect / IndexedIndirect            vkCmdDrawIndirect / vkCmdDrawIndexedIndirect
     *   IndirectCount / IndexedIndirectCount  vkCmdDraw(Indexed)IndirectCount   (GPU-written count)
     *   Multi / MultiIndexed                  vkCmdDrawMulti(Indexed)EXT        (VK_EXT_multi_draw)
     *
     * Buffers are raw VkBuffers for now (the graph doesn't own buffers yet). A buffer used as
     * indirect args/count must still be made visible to DRAW_INDIRECT by whatever produced it
     * (compute cull -> barrier -> draw): the graph can't see it until buffers are graph resources.
     */
    namespace DrawCmd
    {
        struct Direct
        {
            uint32_t vertexCount;
            uint32_t instanceCount = 1;
            uint32_t firstVertex   = 0;
            uint32_t firstInstance = 0;
        };

        struct Indexed
        {
            uint32_t indexCount;
            uint32_t instanceCount = 1;
            uint32_t firstIndex    = 0;
            int32_t vertexOffset   = 0;
            uint32_t firstInstance = 0;
        };

        struct Indirect
        {
            VkBuffer args;
            VkDeviceSize offset = 0;
            uint32_t drawCount  = 1;
            uint32_t stride     = sizeof(VkDrawIndirectCommand);
        };

        struct IndexedIndirect
        {
            VkBuffer args;
            VkDeviceSize offset = 0;
            uint32_t drawCount  = 1;
            uint32_t stride     = sizeof(VkDrawIndexedIndirectCommand);
        };

        struct IndirectCount
        {
            VkBuffer args;
            VkDeviceSize offset;
            VkBuffer count;
            VkDeviceSize countOffset;
            uint32_t maxDraws;
            uint32_t stride = sizeof(VkDrawIndirectCommand);
        };

        struct IndexedIndirectCount
        {
            VkBuffer args;
            VkDeviceSize offset;
            VkBuffer count;
            VkDeviceSize countOffset;
            uint32_t maxDraws;
            uint32_t stride = sizeof(VkDrawIndexedIndirectCommand);
        };

        struct Multi
        {
            std::span<const VkMultiDrawInfoEXT> draws;
            uint32_t instanceCount = 1;
            uint32_t firstInstance = 0;
        };

        struct MultiIndexed
        {
            std::span<const VkMultiDrawIndexedInfoEXT> draws;
            uint32_t instanceCount      = 1;
            uint32_t firstInstance      = 0;
            const int32_t *vertexOffset = nullptr; // null -> use each entry's own vertexOffset
        };
    } // namespace DrawCmd

    using DrawCall = std::variant<DrawCmd::Direct, DrawCmd::Indexed, DrawCmd::Indirect, DrawCmd::IndexedIndirect,
                                  DrawCmd::IndirectCount, DrawCmd::IndexedIndirectCount, DrawCmd::Multi,
                                  DrawCmd::MultiIndexed>;

    namespace FrameGraphDetail
    {
        struct DrawRecorder
        {
            VkCommandBuffer cmd;

            void operator()(const DrawCmd::Direct &d) const
            {
                vkCmdDraw(cmd, d.vertexCount, d.instanceCount, d.firstVertex, d.firstInstance);
            }

            void operator()(const DrawCmd::Indexed &d) const
            {
                vkCmdDrawIndexed(cmd, d.indexCount, d.instanceCount, d.firstIndex, d.vertexOffset, d.firstInstance);
            }

            void operator()(const DrawCmd::Indirect &d) const
            {
                vkCmdDrawIndirect(cmd, d.args, d.offset, d.drawCount, d.stride);
            }

            void operator()(const DrawCmd::IndexedIndirect &d) const
            {
                vkCmdDrawIndexedIndirect(cmd, d.args, d.offset, d.drawCount, d.stride);
            }

            void operator()(const DrawCmd::IndirectCount &d) const
            {
                // No sane CPU fallback: the count lives on the GPU. Skip loudly rather than
                // draw maxDraws entries of args the producer never meant to be drawn.
                if (!vkCmdDrawIndirectCount)
                {
                    static bool warned = false;
                    if (!std::exchange(warned, true))
                        Log::Error("DrawCmd::IndirectCount: vkCmdDrawIndirectCount unavailable; draw skipped");
                    return;
                }
                vkCmdDrawIndirectCount(cmd, d.args, d.offset, d.count, d.countOffset, d.maxDraws, d.stride);
            }

            void operator()(const DrawCmd::IndexedIndirectCount &d) const
            {
                if (!vkCmdDrawIndexedIndirectCount)
                {
                    static bool warned = false;
                    if (!std::exchange(warned, true))
                        Log::Error("DrawCmd::IndexedIndirectCount: vkCmdDrawIndexedIndirectCount unavailable; draw "
                                   "skipped");
                    return;
                }
                vkCmdDrawIndexedIndirectCount(cmd, d.args, d.offset, d.count, d.countOffset, d.maxDraws, d.stride);
            }

            void operator()(const DrawCmd::Multi &d) const
            {
                if (d.draws.empty())
                    return;

                // VK_EXT_multi_draw is only loaded when the device enabled it; otherwise the
                // function pointer is null and this degrades to a loop of vkCmdDraw.
                if (vkCmdDrawMultiEXT)
                {
                    vkCmdDrawMultiEXT(cmd, static_cast<uint32_t>(d.draws.size()), d.draws.data(), d.instanceCount,
                                      d.firstInstance, sizeof(VkMultiDrawInfoEXT));
                    return;
                }

                for (const auto &v: d.draws)
                    vkCmdDraw(cmd, v.vertexCount, d.instanceCount, v.firstVertex, d.firstInstance);
            }

            void operator()(const DrawCmd::MultiIndexed &d) const
            {
                if (d.draws.empty())
                    return;

                if (vkCmdDrawMultiIndexedEXT)
                {
                    vkCmdDrawMultiIndexedEXT(cmd, static_cast<uint32_t>(d.draws.size()), d.draws.data(),
                                             d.instanceCount, d.firstInstance, sizeof(VkMultiDrawIndexedInfoEXT),
                                             d.vertexOffset);
                    return;
                }

                for (const auto &i: d.draws)
                    vkCmdDrawIndexed(cmd, i.indexCount, d.instanceCount, i.firstIndex,
                                     d.vertexOffset ? *d.vertexOffset : i.vertexOffset, d.firstInstance);
            }
        };
    } // namespace FrameGraphDetail

    /** Records one DrawCall into an open command buffer inside an active render scope. */
    inline void RecordDraw(VkCommandBuffer cmd, const DrawCall &call)
    {
        std::visit(FrameGraphDetail::DrawRecorder{cmd}, call);
    }
} // namespace SF::Engine
