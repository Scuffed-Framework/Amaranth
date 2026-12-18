#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <Rendering/RHI/Descriptors/BindGroup.hpp>

#include "FrameGraph.hpp"

namespace SF::Engine
{
    /**
     * @brief A bind group that tracks frame-graph images: the graph's answer to "my descriptors point at an
     * attachment that was reallocated".
     *
     * Declare bindings once (`Sampled`, `Storage`, ... name a graph resource, not an image), then call Bind() every
     * frame. Bind() compares each resource's generation with what the set was last written with and rewrites only
     * what changed (window resize, a transient reallocated by a recompile, an imported image replaced).
     *
     * One bind group is kept per frame in flight, and only the slot of the current frame is rewritten, so a set
     * is never modified while an earlier, still-executing frame uses it.
     *
     * Only the pipeline's own set 0 (or the given `set`) is managed; samplers shared by all pipelines
     * (SharedSamplers) and per-pass buffers/uniforms are bound/written by the caller.
     */
    class GraphBindGroup : NoCopy
    {
    public:
        GraphBindGroup(const Pipeline &pipeline, const FrameGraph &graph, uint32_t set = 0);

        /// Sampled image (SampledImage). Layout defaults to ShaderReadOnly; for a depth image bound while it is a
        /// read-only depth attachment pass DepthStencilReadOnly.
        GraphBindGroup &Sampled(uint32_t binding, ResourceHandle resource,
                                RHI::ImageLayout layout = RHI::ImageLayout::ShaderReadOnly,
                                uint32_t arrayElement   = 0);

        /// Combined image sampler with an explicit sampler.
        GraphBindGroup &SampledWith(uint32_t binding, ResourceHandle resource, RHI::RhiSampler sampler,
                                    RHI::ImageLayout layout = RHI::ImageLayout::ShaderReadOnly,
                                    uint32_t arrayElement   = 0);

        /// Storage image over the whole resource (General layout).
        GraphBindGroup &Storage(uint32_t binding, ResourceHandle resource, uint32_t arrayElement = 0);

        /// Storage image over a single mip level.
        GraphBindGroup &StorageMip(uint32_t binding, ResourceHandle resource, uint32_t mip, uint32_t arrayElement = 0);

        /// Sampled image over a single mip level. `layout` must match the state the resource is in during the
        /// pass (General while a pass is also writing other mips of it as storage).
        GraphBindGroup &SampledMip(uint32_t binding, ResourceHandle resource, uint32_t mip,
                                   RHI::ImageLayout layout = RHI::ImageLayout::ShaderReadOnly,
                                   uint32_t arrayElement   = 0);

        /// A fixed entry (buffer, sampler, imported image...). Written once per frame slot.
        GraphBindGroup &Entry(const RHI::BindGroupEntry &entry);

        /// Rewrites stale bindings of this frame's slot, then binds the slot's group at the set index.
        void Bind(RHI::CommandList &cmd, std::span<const uint32_t> dynamicOffsets = {});

        /// Rewrites stale bindings for the current frame slot without binding (e.g. when recording is deferred).
        void Refresh();

    private:
        struct ImageBinding
        {
            uint32_t binding;
            uint32_t arrayElement;
            RHI::DescriptorType type;
            ResourceHandle resource;
            RHI::ImageLayout layout;
            RHI::RhiSampler sampler;
            int32_t mip; // < 0: whole image
        };

        struct Slot
        {
            explicit Slot(BindGroup &&g) : group(std::move(g)) {}
            BindGroup group;
            std::vector<uint64_t> generations; // per ImageBinding; 0 = never written
            size_t staticsWritten = 0;
        };

        void AddImage(const ImageBinding &binding);

        const Pipeline &pipeline_;
        const FrameGraph &graph_;
        uint32_t set_;

        std::vector<ImageBinding> images_;
        std::vector<RHI::BindGroupEntry> statics_;
        std::vector<Slot> slots_;
    };
} // namespace SF::Engine
