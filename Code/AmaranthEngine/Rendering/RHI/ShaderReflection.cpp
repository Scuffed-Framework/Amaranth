#include "ShaderReflection.hpp"

#include <algorithm>
#include <map>

#include "Device.hpp"

namespace Amaranth::RHI
{
    namespace
    {
        /// Reflection reports runtime-sized (bindless) arrays as count 0, but a layout needs an upper bound.
        /// Use the device's update-after-bind limit for that descriptor kind.
        uint32_t UnboundedCount(Device &device, DescriptorType type)
        {
            const DeviceLimits &l = device.GetLimits();
            uint32_t n            = 0;
            switch (type)
            {
                case DescriptorType::SampledImage:
                case DescriptorType::CombinedImageSampler:
                    n = l.maxBindlessSampledImages;
                    break;
                case DescriptorType::StorageImage:
                    n = l.maxBindlessStorageImages;
                    break;
                case DescriptorType::Sampler:
                    n = l.maxBindlessSamplers;
                    break;
                default:
                    n = l.maxBindlessBuffers;
                    break;
            }
            return n ? n : 1024;
        }
    } // namespace

    Expected<std::vector<BindLayoutEntry>> MergeReflectedBindings(Device &device, std::span<const RhiShader> shaders,
                                                                  uint32_t set, BindingFlags extraFlags)
    {
        std::map<uint32_t, BindLayoutEntry> merged; // keyed by binding, ordered

        for (const RhiShader sh: shaders)
        {
            const ShaderReflection *refl = device.GetShaderReflection(sh);
            if (!refl)
                return std::unexpected(Result::InvalidHandle);

            for (const ReflectedBinding &b: refl->bindings)
            {
                if (b.set != set)
                    continue;

                auto [it, inserted] = merged.try_emplace(b.binding);
                BindLayoutEntry &e  = it->second;
                if (inserted)
                {
                    e.binding = b.binding;
                    e.type    = b.type;
                    e.count   = b.unbounded ? UnboundedCount(device, b.type) : b.count;
                    e.stages  = b.stages;
                    e.flags   = extraFlags;
                    if (b.unbounded)
                        e.flags |= BindingFlags::VariableCount | BindingFlags::PartiallyBound |
                                   BindingFlags::UpdateAfterBind;
                    continue;
                }
                if (e.type != b.type)
                    return std::unexpected(Result::PipelineIncompatible); // same slot, different resource types
                e.stages |= b.stages;
                if (!b.unbounded)
                    e.count = std::max(e.count, b.count);
            }
        }

        std::vector<BindLayoutEntry> out;
        out.reserve(merged.size());
        for (auto &[_, e]: merged)
            out.push_back(e);
        return out;
    }

    Expected<RhiBindLayout> CreateBindLayoutFromShaders(Device &device, std::span<const RhiShader> shaders,
                                                        uint32_t set, BindingFlags extraFlags, const char *debugName)
    {
        auto entries = MergeReflectedBindings(device, shaders, set, extraFlags);
        if (!entries)
            return std::unexpected(entries.error());

        BindLayoutDesc desc;
        desc.entries   = *entries;
        desc.debugName = debugName;
        return device.CreateBindLayout(desc);
    }

} // namespace Amaranth::RHI
