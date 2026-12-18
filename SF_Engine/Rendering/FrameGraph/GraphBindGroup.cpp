#include "GraphBindGroup.hpp"
#include <algorithm>

namespace SF::Engine
{
    GraphBindGroup::GraphBindGroup(const Pipeline &pipeline, const FrameGraph &graph, const uint32_t set) :
        pipeline_(pipeline), graph_(graph), set_(set)
    {
        const uint32_t frames = std::max(1u, RHI::MainDevice().GetFramesInFlight());
        slots_.reserve(frames);
        for (uint32_t i = 0; i < frames; ++i)
            slots_.emplace_back(BindGroup(pipeline, set));
    }

    void GraphBindGroup::AddImage(const ImageBinding &binding)
    {
        // Shaders routinely lose bindings to dead-code elimination; the layout only has what the shader uses.
        if (set_ == 0 && !pipeline_.HasBinding(binding.binding))
            return;

        images_.push_back(binding);
        for (auto &s: slots_)
            s.generations.push_back(0);
    }

    GraphBindGroup &GraphBindGroup::Sampled(const uint32_t binding, const ResourceHandle resource,
                                            const RHI::ImageLayout layout, const uint32_t arrayElement)
    {
        AddImage({binding, arrayElement, RHI::DescriptorType::SampledImage, resource, layout, {}, -1});
        return *this;
    }

    GraphBindGroup &GraphBindGroup::SampledWith(const uint32_t binding, const ResourceHandle resource,
                                                const RHI::RhiSampler sampler, const RHI::ImageLayout layout,
                                                const uint32_t arrayElement)
    {
        AddImage({binding, arrayElement, RHI::DescriptorType::CombinedImageSampler, resource, layout, sampler, -1});
        return *this;
    }

    GraphBindGroup &GraphBindGroup::Storage(const uint32_t binding, const ResourceHandle resource,
                                            const uint32_t arrayElement)
    {
        AddImage({binding,
                  arrayElement,
                  RHI::DescriptorType::StorageImage,
                  resource,
                  RHI::ImageLayout::General,
                  {},
                  -1});
        return *this;
    }

    GraphBindGroup &GraphBindGroup::StorageMip(const uint32_t binding, const ResourceHandle resource,
                                               const uint32_t mip, const uint32_t arrayElement)
    {
        AddImage({binding,
                  arrayElement,
                  RHI::DescriptorType::StorageImage,
                  resource,
                  RHI::ImageLayout::General,
                  {},
                  static_cast<int32_t>(mip)});
        return *this;
    }

    GraphBindGroup &GraphBindGroup::SampledMip(const uint32_t binding, const ResourceHandle resource,
                                               const uint32_t mip, const RHI::ImageLayout layout,
                                               const uint32_t arrayElement)
    {
        AddImage({binding,
                  arrayElement,
                  RHI::DescriptorType::SampledImage,
                  resource,
                  layout,
                  {},
                  static_cast<int32_t>(mip)});
        return *this;
    }

    GraphBindGroup &GraphBindGroup::Entry(const RHI::BindGroupEntry &entry)
    {
        if (set_ == 0 && !pipeline_.HasBinding(entry.binding))
            return *this;
        statics_.push_back(entry);
        return *this;
    }

    void GraphBindGroup::Refresh()
    {
        Slot &slot = slots_[RHI::MainDevice().GetFrameSlot() % slots_.size()];

        std::vector<RHI::BindGroupEntry> writes;

        for (; slot.staticsWritten < statics_.size(); ++slot.staticsWritten)
            writes.push_back(statics_[slot.staticsWritten]);

        for (size_t i = 0; i < images_.size(); ++i)
        {
            const ImageBinding &b = images_[i];

            uint64_t generation = 0;
            const GraphImage g  = graph_.Resolve(b.resource, &generation);
            if (!g || generation == slot.generations[i])
                continue; // unavailable (retried next frame) or unchanged

            // Storage writes to a cube go through a 2D-array view; everything else uses the image's natural view.
            const bool storage = b.type == RHI::DescriptorType::StorageImage;

            RHI::BindGroupEntry e;
            e.binding      = b.binding;
            e.arrayElement = b.arrayElement;
            e.type         = b.type;
            e.sampler      = b.sampler;
            e.layout       = b.layout;
            if (b.mip >= 0)
                e.view = graph_.GetSubresourceView(b.resource, static_cast<uint32_t>(b.mip), 1, 0, g.arrayLayers,
                                                   storage);
            else if (storage)
                e.view = graph_.GetSubresourceView(b.resource, 0, g.mipLevels, 0, g.arrayLayers, true);
            else
                e.view = g.view;
            if (!e.view)
                continue;

            writes.push_back(e);
            slot.generations[i] = generation;
        }

        if (!writes.empty())
            slot.group.Update(writes);
    }

    void GraphBindGroup::Bind(RHI::CommandList &cmd, const std::span<const uint32_t> dynamicOffsets)
    {
        Refresh();
        slots_[RHI::MainDevice().GetFrameSlot() % slots_.size()].group.Bind(cmd, dynamicOffsets);
    }
} // namespace SF::Engine
