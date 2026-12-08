#pragma once

#include <Rendering/RHI/Images/Image.hpp>

namespace SF::Engine
{
    class RhiRenderStage;

    /**
     * @brief Owns the colour attachment images of a render stage.
     *
     * Historically this also built one VkFramebuffer per swapchain image against a VkRenderPass.
     * Rendering is dynamic now (RhiRenderStage::BeginSubpass), so only the images remain; the
     * name is kept because Framebuffer::GetAttachment() is used throughout the renderer.
     * Depth and swapchain attachments have a null entry here (they live in the stage / swapchain).
     */
    class Framebuffer : NoCopy
    {
    public:
        Framebuffer(const RhiRenderStage &renderStage, const UVec2 &extent,
                    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT);
        ~Framebuffer() = default;

        [[nodiscard]] Image2d *GetAttachment(uint32_t index) const { return imageAttachments[index].get(); }

        [[nodiscard]] const std::vector<std::unique_ptr<Image2d>> &GetImageAttachments() const { return imageAttachments; }

    private:
        std::vector<std::unique_ptr<Image2d>> imageAttachments;
    };
} // namespace SF::Engine
