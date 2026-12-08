#include "GraphDescriptorSet.hpp"

#include <algorithm>
#include <optional>

#include <Rendering/RHI/Descriptors/DescriptorSetBuilder.hpp>

namespace SF::Engine
{
    GraphDescriptorSet::GraphDescriptorSet(const Pipeline &pipeline, const FrameGraph &graph) :
        pipeline_(pipeline), graph_(graph), set_(std::make_unique<DescriptorSet>(pipeline))
    {
    }

    GraphDescriptorSet::Binding &GraphDescriptorSet::Slot(uint32_t binding, Kind kind)
    {
        // Re-declaring a binding replaces it and forces a rewrite on the next Refresh().
        if (const auto it = std::ranges::find(bindings_, binding, &Binding::binding); it != bindings_.end())
        {
            *it = Binding{.kind = kind, .binding = binding};
            return *it;
        }
        return bindings_.emplace_back(Binding{.kind = kind, .binding = binding});
    }

    GraphDescriptorSet &GraphDescriptorSet::Sampled(uint32_t binding, ResourceHandle resource, VkSampler sampler,
                                                    VkImageLayout layout)
    {
        auto &b    = Slot(binding, Kind::Image);
        b.resource = resource;
        b.type     = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        b.layout   = layout;
        b.sampler  = sampler;
        return *this;
    }

    GraphDescriptorSet &GraphDescriptorSet::Storage(uint32_t binding, ResourceHandle resource)
    {
        auto &b    = Slot(binding, Kind::Image);
        b.resource = resource;
        b.type     = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        b.layout   = VK_IMAGE_LAYOUT_GENERAL;
        return *this;
    }

    GraphDescriptorSet &GraphDescriptorSet::Buffer(uint32_t binding, VkBuffer buffer, VkDescriptorType type,
                                                   VkDeviceSize offset, VkDeviceSize range)
    {
        auto &b  = Slot(binding, Kind::Buffer);
        b.buffer = buffer;
        b.type   = type;
        b.offset = offset;
        b.range  = range;
        return *this;
    }

    void GraphDescriptorSet::Refresh()
    {
        // Built lazily: DescriptorSetWrites holds std::deques, which allocate on construction in
        // libstdc++, and the common case (nothing changed) shouldn't pay that every frame.
        std::optional<DescriptorSetWriteBuilder> builder;
        const auto writer = [&]() -> DescriptorSetWriteBuilder &
        {
            if (!builder)
                builder.emplace(*set_, pipeline_);
            return *builder;
        };

        for (auto &b: bindings_)
        {
            if (b.kind == Kind::Buffer)
            {
                if (!b.dirty)
                    continue;
                writer().Buffer(b.binding, b.buffer, b.type, b.offset, b.range);
                b.dirty = false;
                continue;
            }

            uint64_t generation = 0;
            const Texture tex   = graph_.Resolve(b.resource, &generation);
            if (generation == b.writtenGeneration)
                continue;
            if (tex.view == VK_NULL_HANDLE)
                continue; // not created yet; retry next frame

            if (b.sampler != VK_NULL_HANDLE)
                writer().CombinedImageSampler(b.binding, tex.view, b.sampler, b.layout);
            else
                writer().Image(b.binding, tex.view, b.layout, b.type);
            b.writtenGeneration = generation;
        }

        if (builder)
            builder->Build().Apply();
    }
} // namespace SF::Engine
