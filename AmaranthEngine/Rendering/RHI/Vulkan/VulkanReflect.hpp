#pragma once
#include <span>
#include <string_view>

#include <Rendering/RHI/ShaderReflection.hpp>

namespace Amaranth::RHI::Vulkan
{
    /// Reflects a SPIR-V module (as produced by Slang) into the neutral ShaderReflection.
    /// Returns `valid == false` if the module can't be parsed.
    [[nodiscard]] ShaderReflection ReflectSpirv(std::span<const std::byte> spirv, ShaderStage stage,
                                                std::string_view entry);
} // namespace Amaranth::RHI::Vulkan
