#pragma once

#include <cstdint>
#include <utility>
#include <vector>

#include <volk.h>

namespace SF::Engine
{
    /**
     * @brief The attachment formats a graphics pipeline renders into (VkPipelineRenderingCreateInfo).
     *
     * With dynamic rendering a pipeline needs formats, not a render pass / subpass. Building
     * pipelines from this decouples them from `Pipeline::Stage`:
     *
     *   - from a frame-graph pass declaration (the intended way):
     *       void Declare(PassBuilder &b) {
     *           b.ColorAttachment(hdr, 0);
     *           pipeline_ = RenderPipelineBuilder().Shader(...).Create(b.Targets());
     *       }
     *   - spelled out:   RenderTargetFormats{.color = {VK_FORMAT_R16G16B16A16_SFLOAT}}
     *   - legacy bridge: RenderTargetFormats::FromStage(stage)  (what the Stage-based constructor
     *     does internally; handy while migrating a pass).
     *
     * Colour formats are in fragment-output location order.
     */
    struct RenderTargetFormats
    {
        std::vector<VkFormat> color;
        VkFormat depth                = VK_FORMAT_UNDEFINED;
        VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;

        /// Formats of one (render stage, subpass), as RhiRenderStage::GetSubpassFormats() reports them.
        [[nodiscard]] static RenderTargetFormats FromStage(const std::pair<uint32_t, uint32_t> &stage);
    };
} // namespace SF::Engine
