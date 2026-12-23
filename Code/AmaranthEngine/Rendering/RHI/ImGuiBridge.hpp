#pragma once
#include <cstdint>
#include <functional>

#include "Handle.hpp"
#include "Types.hpp"

namespace Amaranth::RHI
{
    /**
     * Lets engine resource wrappers (Image) obtain an ImGui texture id without including any backend's ImGui
     * implementation. The active backend installs the callback once after device creation
     * (Vulkan: RHI::Vulkan::InstallImGuiBridge()). Until it is installed, AddTexture returns 0.
     */
    struct ImGuiBridge
    {
        using AddTextureFn = std::function<uint64_t(RhiSampler sampler, RhiImageView view, ImageLayout layout)>;
        static inline AddTextureFn AddTexture;

        [[nodiscard]] static uint64_t Add(RhiSampler sampler, RhiImageView view,
                                          ImageLayout layout = ImageLayout::ShaderReadOnly)
        {
            return AddTexture ? AddTexture(sampler, view, layout) : 0;
        }
    };
} // namespace Amaranth::RHI
