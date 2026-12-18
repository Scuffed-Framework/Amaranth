#include "SharedSamplers.hpp"

#include <stdexcept>
#include <string>

namespace SF::Engine
{
    namespace
    {
        RHI::SamplerDesc MakeDesc(RHI::ImageFilter filter, RHI::SamplerAddressMode mode, RHI::BorderColor border,
                                  bool mipFilter)
        {
            RHI::SamplerDesc d;
            d.magFilter     = filter;
            d.minFilter     = filter;
            d.mipmap        = mipFilter ? RHI::MipmapMode::Linear : RHI::MipmapMode::Nearest;
            d.u = d.v = d.w = mode;
            d.maxAnisotropy = 1.0f;
            d.border        = border;
            d.minLod        = 0.0f;
            d.maxLod        = mipFilter ? 1000.0f : 0.0f; // 1000 = unclamped, like VK_LOD_CLAMP_NONE
            return d;
        }
    } // namespace

    void SharedSamplers::CreateSamplers()
    {
        using F = RHI::ImageFilter;
        using M = RHI::SamplerAddressMode;
        using B = RHI::BorderColor;

        // In binding order (see the header).
        const RHI::SamplerDesc descs[kSamplerCount] = {
                MakeDesc(F::Nearest, M::ClampToEdge, B::OpaqueBlack, false),        // 0 point clamp-edge
                MakeDesc(F::Nearest, M::ClampToBorder, B::TransparentBlack, false), // 1 point clamp-border 0000
                MakeDesc(F::Nearest, M::Repeat, B::OpaqueBlack, false),             // 2 point repeat
                MakeDesc(F::Linear, M::ClampToEdge, B::OpaqueBlack, false),         // 3 linear clamp-edge
                MakeDesc(F::Linear, M::ClampToBorder, B::TransparentBlack, false),  // 4 linear clamp-border 0000
                MakeDesc(F::Linear, M::Repeat, B::OpaqueBlack, false),              // 5 linear repeat
                MakeDesc(F::Linear, M::ClampToBorder, B::OpaqueWhite, false),       // 6 linear clamp-border 1111
                MakeDesc(F::Nearest, M::ClampToBorder, B::OpaqueWhite, false),      // 7 point clamp-border 1111
                MakeDesc(F::Linear, M::ClampToEdge, B::OpaqueBlack, true),          // 8 linear clamp-edge + mips
                MakeDesc(F::Linear, M::Repeat, B::OpaqueBlack, true),               // 9 linear repeat + mips
        };

        RHI::Device &dev = RHI::MainDevice();

        try
        {
            for (uint32_t i = 0; i < kSamplerCount; ++i)
            {
                auto s = dev.CreateSampler(descs[i]);
                if (!s)
                    throw std::runtime_error(std::string("Failed to create shared sampler: ") +
                                             RHI::ToString(s.error()));
                samplers_[i] = *s;
            }

            std::array<RHI::BindLayoutEntry, kSamplerCount> entries{};
            for (uint32_t i = 0; i < kSamplerCount; ++i)
            {
                entries[i].binding = i;
                entries[i].type    = RHI::DescriptorType::Sampler;
                entries[i].count   = 1;
                entries[i].stages  = RHI::ShaderStage::All; // used from compute + fragment shaders alike
            }
            RHI::BindLayoutDesc layoutDesc;
            layoutDesc.entries   = entries;
            layoutDesc.debugName = "SharedSamplers.Layout";
            auto layout          = dev.CreateBindLayout(layoutDesc);
            if (!layout)
                throw std::runtime_error(std::string("Failed to create shared sampler layout: ") +
                                         RHI::ToString(layout.error()));
            layout_ = *layout;

            std::array<RHI::BindGroupEntry, kSamplerCount> writes{};
            for (uint32_t i = 0; i < kSamplerCount; ++i)
            {
                writes[i].binding = i;
                writes[i].type    = RHI::DescriptorType::Sampler;
                writes[i].sampler = samplers_[i];
            }
            RHI::BindGroupDesc groupDesc;
            groupDesc.layout    = layout_;
            groupDesc.entries   = writes;
            groupDesc.debugName = "SharedSamplers.Group";
            auto group          = dev.CreateBindGroup(groupDesc);
            if (!group)
                throw std::runtime_error(std::string("Failed to create shared sampler group: ") +
                                         RHI::ToString(group.error()));
            group_ = *group;
        } catch (...)
        {
            DestroySamplers();
            throw;
        }
    }

    void SharedSamplers::Bind(RHI::CommandList &cmd, uint32_t setIndex) { cmd.BindGroup(setIndex, group_); }

    void SharedSamplers::DestroySamplers()
    {
        if (RHI::HasMainDevice())
        {
            RHI::Device &dev = RHI::MainDevice();
            if (group_)
                dev.Destroy(group_);
            if (layout_)
                dev.Destroy(layout_);
            for (const RHI::RhiSampler s: samplers_)
                if (s)
                    dev.Destroy(s);
        }
        group_  = {};
        layout_ = {};
        samplers_.fill({});
    }
} // namespace SF::Engine
