#pragma once

#include <vector>

#include <Core/Patterns.hpp>
#include <Engine/Log/Log.hpp>
#include <Rendering/RHI/Memory/StorageBuffer.hpp>
#include <Rendering/RHI/Memory/UniformBuffer.hpp>

#include "BasicDescriptor.hpp"
#include "BindGroup.hpp"

namespace SF::Engine
{
    /// The accumulated writes of a BindGroupWriteBuilder; Apply() performs them.
    struct BindGroupWrites
    {
        const BindGroup *dst = nullptr;
        std::vector<RHI::BindGroupEntry> entries;

        RHI::Result Apply() const
        {
            if (!dst || entries.empty())
                return RHI::Result::Ok;
            return dst->Update(entries);
        }
    };

    /**
     * @brief Fluent writer for a BindGroup: `BindGroupWriteBuilder(group,
     * pipeline).Buffer(...).Image(...).Build().Apply()`.
     *
     * With a pipeline, writes to bindings the pipeline doesn't declare in set 0 are skipped with a warning (shaders
     * routinely drop unused bindings during optimisation). The builder keeps a pointer to `dst`; it must outlive it.
     */
    class BindGroupWriteBuilder : public BuilderPattern<BindGroupWriteBuilder, BindGroupWrites>
    {
    public:
        explicit BindGroupWriteBuilder(const BindGroup &dst) noexcept { m_Product.dst = &dst; }
        BindGroupWriteBuilder(const BindGroup &dst, const Pipeline &pipeline) noexcept : m_Pipeline(&pipeline)
        {
            m_Product.dst = &dst;
        }

        /// Raw buffer. `range` of ~0 binds from `offset` to the end of the buffer.
        BindGroupWriteBuilder &Buffer(uint32_t binding, RHI::RhiBuffer buffer,
                                      RHI::DescriptorType type = RHI::DescriptorType::UniformBuffer,
                                      uint64_t offset = 0, uint64_t range = ~0ull)
        {
            RHI::BindGroupEntry e;
            e.binding = binding;
            e.type    = type;
            e.buffer  = buffer;
            e.offset  = offset;
            e.range   = range;
            return Entry(e);
        }

        BindGroupWriteBuilder &Buffer(uint32_t binding, const UniformBuffer &buffer, uint64_t offset = 0,
                                      uint64_t range = ~0ull)
        {
            return Entry(buffer.GetBindEntry(binding, offset, range));
        }

        BindGroupWriteBuilder &Buffer(uint32_t binding, const StorageBuffer &buffer, uint64_t offset = 0,
                                      uint64_t range = ~0ull)
        {
            return Entry(buffer.GetBindEntry(binding, offset, range));
        }

        /// Sampled/storage image view (no sampler). Storage images must be in General.
        BindGroupWriteBuilder &Image(uint32_t binding, RHI::RhiImageView view, RHI::ImageLayout layout,
                                     RHI::DescriptorType type = RHI::DescriptorType::SampledImage)
        {
            RHI::BindGroupEntry e;
            e.binding = binding;
            e.type    = type;
            e.view    = view;
            e.layout  = layout;
            return Entry(e);
        }

        /// An engine image (Image2d, ImageDepth, ...) via its own view / sampler / resting layout.
        BindGroupWriteBuilder &Image(uint32_t binding, const Descriptor &image,
                                     RHI::DescriptorType type = RHI::DescriptorType::SampledImage)
        {
            return Entry(image.GetBindEntry(binding, type));
        }

        BindGroupWriteBuilder &CombinedImageSampler(uint32_t binding, RHI::RhiImageView view, RHI::RhiSampler sampler,
                                                    RHI::ImageLayout layout)
        {
            RHI::BindGroupEntry e;
            e.binding = binding;
            e.type    = RHI::DescriptorType::CombinedImageSampler;
            e.view    = view;
            e.sampler = sampler;
            e.layout  = layout;
            return Entry(e);
        }

        BindGroupWriteBuilder &Sampler(uint32_t binding, RHI::RhiSampler sampler)
        {
            RHI::BindGroupEntry e;
            e.binding = binding;
            e.type    = RHI::DescriptorType::Sampler;
            e.sampler = sampler;
            return Entry(e);
        }

        /// Escape hatch for anything the helpers don't cover.
        BindGroupWriteBuilder &Entry(const RHI::BindGroupEntry &entry)
        {
            if (m_Pipeline && !m_Pipeline->HasBinding(entry.binding))
            {
                Log::Warning("Skipping write to binding {}: not in pipeline layout", entry.binding);
                return Self();
            }
            m_Product.entries.push_back(entry);
            return Self();
        }

    private:
        const Pipeline *m_Pipeline = nullptr;
    };
} // namespace SF::Engine
