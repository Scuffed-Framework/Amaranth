#pragma once

#include <cstdint>
#include <vector>

#include <Rendering/RHI/Types.hpp>

namespace SF::Engine
{
    /**
     * @brief The attachment formats a graphics pipeline renders into (dynamic rendering: a pipeline declares
     * formats, not a render pass).
     *
     * Normally taken from the pass declaring the attachments (`b.Targets()` in a pass's Declare), so a pipeline
     * can never disagree with the images the frame graph actually binds. Colour formats are in fragment-output
     * location order.
     */
    struct RenderTargetFormats
    {
        std::vector<RHI::ImageFormat> color;
        RHI::ImageFormat depth = RHI::ImageFormat::Undefined;
        uint32_t samples       = 1;
    };
} // namespace SF::Engine
