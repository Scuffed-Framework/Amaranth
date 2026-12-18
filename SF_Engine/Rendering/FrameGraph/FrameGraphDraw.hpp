#pragma once

#include <cstdint>
#include <span>
#include <utility>
#include <variant>

#include <Engine/Log/Log.hpp>
#include <Rendering/RHI/CommandList.hpp>

namespace SF::Engine
{
    /**
     * Draw variants a pass can submit through PassContext::Submit() / RecordDraw().
     *
     *   Direct / Indexed                      Draw / DrawIndexed
     *   Indirect / IndexedIndirect            DrawIndirect / DrawIndexedIndirect
     *   IndexedIndirectCount                  DrawIndexedIndirectCount (GPU-written count; needs the device feature)
     *   Multi / MultiIndexed                  a batch of draws sharing instance state
     *
     * There is no RHI primitive for non-indexed indirect-count or for multi-draw, so Multi/MultiIndexed are recorded
     * as a loop (a backend that gains a native multi-draw can take them over transparently) and a non-indexed
     * IndirectCount is reported as unsupported instead of silently drawing the wrong thing.
     *
     * Buffers are RHI handles. A buffer used as indirect args/count must already be in IndirectArgument state:
     * the graph doesn't track buffers yet, so whatever produced it (compute cull) records that barrier.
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
            RHI::RhiBuffer args;
            uint64_t offset    = 0;
            uint32_t drawCount = 1;
            uint32_t stride    = sizeof(RHI::DrawIndirectCommand);
        };

        struct IndexedIndirect
        {
            RHI::RhiBuffer args;
            uint64_t offset    = 0;
            uint32_t drawCount = 1;
            uint32_t stride    = sizeof(RHI::DrawIndexedIndirectCommand);
        };

        /// Non-indexed draw with a GPU-written count. Not available on the RHI yet (see above).
        struct IndirectCount
        {
            RHI::RhiBuffer args;
            uint64_t offset;
            RHI::RhiBuffer count;
            uint64_t countOffset;
            uint32_t maxDraws;
            uint32_t stride = sizeof(RHI::DrawIndirectCommand);
        };

        struct IndexedIndirectCount
        {
            RHI::RhiBuffer args;
            uint64_t offset;
            RHI::RhiBuffer count;
            uint64_t countOffset;
            uint32_t maxDraws;
            uint32_t stride = sizeof(RHI::DrawIndexedIndirectCommand);
        };

        struct MultiDrawInfo
        {
            uint32_t firstVertex;
            uint32_t vertexCount;
        };

        struct MultiDrawIndexedInfo
        {
            uint32_t firstIndex;
            uint32_t indexCount;
            int32_t vertexOffset = 0;
        };

        struct Multi
        {
            std::span<const MultiDrawInfo> draws;
            uint32_t instanceCount = 1;
            uint32_t firstInstance = 0;
        };

        struct MultiIndexed
        {
            std::span<const MultiDrawIndexedInfo> draws;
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
            RHI::CommandList &cmd;

            void operator()(const DrawCmd::Direct &d) const
            {
                cmd.Draw(d.vertexCount, d.instanceCount, d.firstVertex, d.firstInstance);
            }

            void operator()(const DrawCmd::Indexed &d) const
            {
                cmd.DrawIndexed(d.indexCount, d.instanceCount, d.firstIndex, d.vertexOffset, d.firstInstance);
            }

            void operator()(const DrawCmd::Indirect &d) const
            {
                cmd.DrawIndirect(d.args, d.offset, d.drawCount, d.stride);
            }

            void operator()(const DrawCmd::IndexedIndirect &d) const
            {
                cmd.DrawIndexedIndirect(d.args, d.offset, d.drawCount, d.stride);
            }

            void operator()(const DrawCmd::IndirectCount &) const
            {
                static bool warned = false;
                if (!std::exchange(warned, true))
                    Log::Error("DrawCmd::IndirectCount: the RHI has no non-indexed indirect-count draw; draw skipped. "
                               "Use IndexedIndirectCount.");
            }

            void operator()(const DrawCmd::IndexedIndirectCount &d) const
            {
                cmd.DrawIndexedIndirectCount(d.args, d.offset, d.count, d.countOffset, d.maxDraws, d.stride);
            }

            void operator()(const DrawCmd::Multi &d) const
            {
                for (const auto &v: d.draws)
                    cmd.Draw(v.vertexCount, d.instanceCount, v.firstVertex, d.firstInstance);
            }

            void operator()(const DrawCmd::MultiIndexed &d) const
            {
                for (const auto &i: d.draws)
                    cmd.DrawIndexed(i.indexCount, d.instanceCount, i.firstIndex,
                                    d.vertexOffset ? *d.vertexOffset : i.vertexOffset, d.firstInstance);
            }
        };
    } // namespace FrameGraphDetail

    /** Records one DrawCall into an open command list inside an active rendering scope. */
    inline void RecordDraw(RHI::CommandList &cmd, const DrawCall &call)
    {
        std::visit(FrameGraphDetail::DrawRecorder{cmd}, call);
    }
} // namespace SF::Engine
