#include "FrameBuffer.hpp"

#include <Rendering/FrameGraph/Stage.hpp>
#include <Rendering/RenderSystem.hpp>

namespace SF::Engine
{
    Framebuffer::Framebuffer(const RhiRenderStage &renderStage, const UVec2 &extent, VkSampleCountFlagBits samples)
    {
        for (const auto &attachment: renderStage.GetAttachments())
        {
            auto attachmentSamples = attachment.IsMultisampled() ? samples : VK_SAMPLE_COUNT_1_BIT;

            switch (attachment.GetType())
            {
                case RhiAttachment::Type::Image:
                    // Created in SHADER_READ_ONLY_OPTIMAL: that is the layout every stage attachment
                    // rests in outside its own rendering scope (RhiRenderStage::EndStage restores
                    // it), and passes that sample an attachment in PreRender (SSR reads "hdr" before
                    // its stage has rendered) assume it, including on the first frame after a rebuild.
                    imageAttachments.emplace_back(std::make_unique<Image2d>(
                            extent, attachment.GetFormat(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT, VK_FILTER_LINEAR,
                            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, attachmentSamples));
                    break;
                case RhiAttachment::Type::RenderPass:
                    break;
                case RhiAttachment::Type::Depth:
                    imageAttachments.emplace_back(nullptr);
                    break;
                case RhiAttachment::Type::Swapchain:
                    imageAttachments.emplace_back(nullptr);
                    break;
            }
        }
    }
} // namespace SF::Engine
