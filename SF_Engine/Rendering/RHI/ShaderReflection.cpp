#include "ShaderReflection.hpp"

#include <algorithm>
#include <map>

#include "Device.hpp"

namespace SF::RHI
{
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
                    e.count   = b.unbounded ? 0 : b.count;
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

    Expected<RhiBindLayout> CreateBindLayoutFromShaders(Device &device, std::span<const RhiShader> shaders, uint32_t set,
                                                        BindingFlags extraFlags, const char *debugName)
    {
        auto entries = MergeReflectedBindings(device, shaders, set, extraFlags);
        if (!entries)
            return std::unexpected(entries.error());

        BindLayoutDesc desc;
        desc.entries   = *entries;
        desc.debugName = debugName;
        return device.CreateBindLayout(desc);
    }

} // namespace SF::RHI
