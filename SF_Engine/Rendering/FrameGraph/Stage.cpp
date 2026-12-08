#include "../FrameGraph/Stage.hpp"
#include <Platform/Windowing/WindowManager.hpp>
#include "../RHI/Images/Image.hpp"
#include "../RenderSystem.hpp"

namespace SF::Engine
{
    RhiRenderStage::RhiRenderStage(std::vector<RhiAttachment> images, std::vector<RhiSubpassType> subpasses,
                                   const RhiViewport &viewport) :
        attachments(std::move(images)), subpasses(std::move(subpasses)), viewport(viewport)
    {
        // Scan attachments to find the depth and swapchain attachments
        for (const auto &attachment: attachments)
        {
            if (attachment.GetType() == RhiAttachment::Type::Depth)
                depthAttachment = attachment;
            else if (attachment.GetType() == RhiAttachment::Type::Swapchain)
                swapchainAttachment = attachment;
        }

        // Build clear values and per-subpass metadata
        for (const auto &subpass: this->subpasses)
        {
            uint32_t colorCount = 0; // excludes depth : this is what RenderPipeline::CreatePipelineMrt()
                                     // uses to size pColorBlendState, which must match the real
                                     // VkSubpassDescription::colorAttachmentCount (Renderpass.cpp
                                     // already separates depth into pDepthStencilAttachment, so a
                                     // depth-inclusive count here mismatches it).
            bool multisampled   = false;

            for (auto bindingIndex: subpass.GetAttachmentBindings())
            {
                auto att = GetAttachment(bindingIndex);
                if (!att)
                    continue;

                VkClearValue clearValue = {};
                if (att->GetType() == RhiAttachment::Type::Depth)
                {
                    clearValue.depthStencil = {0.0f, 0};
                } else
                {
                    auto c           = att->GetClearColor();
                    clearValue.color = {c.r, c.g, c.b, c.a};
                    colorCount++;
                }
                clearValues.emplace_back(clearValue);

                if (att->IsMultisampled())
                    multisampled = true;
            }

            subpassAttachmentCount.emplace_back(colorCount);
            subpassMultisampled.emplace_back(multisampled);
        }
    }

    void RhiRenderStage::Update()
    {
        const auto lastRenderArea = renderArea;

        renderArea.SetOffset(viewport.GetOffset());

        if (viewport.GetSize())
            renderArea.SetExtent(UVec2(viewport.GetScale() * Vec2(*viewport.GetSize())));
        else
        {
            const auto *win = WindowManager::Get() ? WindowManager::Get()->GetWindow(0) : nullptr;
            if (!win)
            {
                outOfDate = false;
                return;
            }
            renderArea.SetExtent(UVec2(viewport.GetScale() * Vec2(win->GetSize())));
        }

        // Don't mark as out of date with a zero extent : window is probably minimized.
        // Rebuilding with zero extent creates an invalid framebuffer and crashes.
        if (renderArea.GetExtent().x == 0 || renderArea.GetExtent().y == 0)
        {
            outOfDate = false;
            return;
        }

        renderArea.SetAspectRatio(static_cast<float>(renderArea.GetExtent().x) /
                                  static_cast<float>(renderArea.GetExtent().y));
        renderArea.SetExtent(renderArea.GetExtent() + renderArea.GetOffset());

        outOfDate = renderArea != lastRenderArea;
    }

    UVec2 RhiRenderStage::GetEffectiveExtent(const RhiSwapchain &swapchain) const
    {
        UVec2 extent = renderArea.GetExtent();
        if (swapchainAttachment)
        {
            // The swapchain stage must cover the swapchain images exactly: smaller leaves an
            // uncleared/black strip along the edge, larger is invalid (framebuffer > attachments).
            // Fullscreen composite passes sample by UV, so a window-vs-swapchain size mismatch of
            // a few pixels just rescales instead of tearing.
            const VkExtent2D sc = swapchain.GetExtent();
            extent              = UVec2{sc.width, sc.height};
        }
        return extent;
    }

    void RhiRenderStage::Rebuild(const RhiSwapchain &swapchain)
    {
        const auto physicalDevice = RenderSystem::Get()->GetPhysicalDevice();

        auto msaaSamples     = physicalDevice->GetMsaaSamples();
        const UVec2 fbExtent = GetEffectiveExtent(swapchain);
        Log::Info("RenderStage::Rebuild extent={}x{}", fbExtent.x, fbExtent.y);

        if (depthAttachment)
        {
            depthStencil = std::make_unique<ImageDepth>(
                    fbExtent, depthAttachment->IsMultisampled() ? msaaSamples : VK_SAMPLE_COUNT_1_BIT);
        }

        // No VkRenderPass / VkFramebuffer any more: rendering is dynamic (BeginSubpass()). The
        // Framebuffer object now just owns the colour attachment images.
        framebuffer = std::make_unique<Framebuffer>(*this, fbExtent, msaaSamples);
        outOfDate   = false;

        descriptors.clear();
        auto where = descriptors.end();

        for (const auto &image: attachments)
        {
            if (image.GetType() == RhiAttachment::Type::Depth)
                where = descriptors.insert(where, {image.GetName(), depthStencil.get()});
            else
                where = descriptors.insert(where, {image.GetName(), framebuffer->GetAttachment(image.GetBinding())});
        }
    }

    std::optional<RhiAttachment> RhiRenderStage::GetAttachment(const std::string &name) const
    {
        for (const auto &attachment: attachments)
        {
            if (attachment.GetName() == name)
            {
                return attachment;
            }
        }
        return std::nullopt;
    }

    std::optional<RhiAttachment> RhiRenderStage::GetAttachment(uint32_t binding) const
    {
        for (const auto &attachment: attachments)
        {
            if (attachment.GetBinding() == binding)
            {
                return attachment;
            }
        }
        return std::nullopt;
    }

    const Descriptor *RhiRenderStage::GetDescriptor(const std::string &name) const
    {
        auto it = descriptors.find(name);
        if (it != descriptors.end())
        {
            return it->second;
        }
        return nullptr;
    }

    RhiRenderStage::SubpassFormats RhiRenderStage::GetSubpassFormats(const uint32_t subpass) const
    {
        SubpassFormats out;
        const VkFormat surfaceFormat = RenderSystem::Get()->GetSurface(0)->GetFormat().format;

        for (const auto binding: subpasses.at(subpass).GetAttachmentBindings())
        {
            const auto att = GetAttachment(binding);
            if (!att)
                continue;

            switch (att->GetType())
            {
                case RhiAttachment::Type::Image:
                    out.color.push_back(att->GetFormat());
                    break;
                case RhiAttachment::Type::Swapchain:
                    out.color.push_back(surfaceFormat);
                    break;
                case RhiAttachment::Type::Depth:
                    if (!depthStencil)
                        throw std::runtime_error("RhiRenderStage::GetSubpassFormats: depth attachment requested "
                                                 "before Rebuild() created it");
                    out.depth = depthStencil->GetFormat();
                    break;
                case RhiAttachment::Type::RenderPass:
                    break;
            }
        }
        return out;
    }

    RhiRenderStage::Target RhiRenderStage::ResolveTarget(const RhiAttachment &attachment,
                                                         const RhiSwapchain &swapchain) const
    {
        Target t;
        switch (attachment.GetType())
        {
            case RhiAttachment::Type::Image:
            {
                Image2d *img       = framebuffer->GetAttachment(attachment.GetBinding());
                t.image            = img->GetImage();
                t.view             = img->GetView();
                t.mipLevels        = img->GetMipLevels();
                t.aspect           = VK_IMAGE_ASPECT_COLOR_BIT;
                t.attachmentLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                t.finalLayout      = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                break;
            }
            case RhiAttachment::Type::Depth:
            {
                t.image     = depthStencil->GetImage();
                t.view      = depthStencil->GetView(); // depth-aspect-only view
                t.mipLevels = 1;
                t.aspect    = VK_IMAGE_ASPECT_DEPTH_BIT;
                if (Image::HasStencil(depthStencil->GetFormat()))
                    t.aspect |= VK_IMAGE_ASPECT_STENCIL_BIT; // barriers must cover both aspects
                t.attachmentLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                t.finalLayout      = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
                t.depth            = true;
                break;
            }
            case RhiAttachment::Type::Swapchain:
                t.image            = swapchain.GetActiveImage();
                t.view             = swapchain.GetImageViews().at(swapchain.GetActiveImageIndex());
                t.attachmentLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                t.finalLayout      = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
                t.swapchain        = true;
                break;
            case RhiAttachment::Type::RenderPass:
                break;
        }
        return t;
    }

    bool RhiRenderStage::IsFirstUse(const uint32_t subpass, const uint32_t binding) const
    {
        for (uint32_t s = 0; s < subpass; ++s)
            for (const auto b: subpasses[s].GetAttachmentBindings())
                if (b == binding)
                    return false;
        return true;
    }

    void RhiRenderStage::BeginStage(VkCommandBuffer cmd, const RhiSwapchain &swapchain) const
    {
        std::vector<VkImageMemoryBarrier2> barriers;
        barriers.reserve(attachments.size());

        for (const auto &attachment: attachments)
        {
            if (attachment.GetType() == RhiAttachment::Type::RenderPass)
                continue;

            const Target t = ResolveTarget(attachment, swapchain);

            VkImageMemoryBarrier2 b{};
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            // Conservative source scope: whatever touched the image before (previous frame, a
            // PreRender compute pass, the acquire semaphore for the swapchain image).
            b.srcStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            b.srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
            if (t.depth)
            {
                b.dstStageMask =
                        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
                b.dstAccessMask =
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            } else
            {
                b.dstStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                b.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            }
            b.oldLayout           = VK_IMAGE_LAYOUT_UNDEFINED; // every attachment is cleared: contents are dead
            b.newLayout           = t.attachmentLayout;
            b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image               = t.image;
            b.subresourceRange    = {t.aspect, 0, t.mipLevels, 0, 1};
            barriers.push_back(b);
        }

        if (barriers.empty())
            return;

        VkDependencyInfo dep{};
        dep.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.imageMemoryBarrierCount = static_cast<uint32_t>(barriers.size());
        dep.pImageMemoryBarriers    = barriers.data();
        vkCmdPipelineBarrier2(cmd, &dep);
    }

    void RhiRenderStage::BeginSubpass(VkCommandBuffer cmd, const RhiSwapchain &swapchain, const uint32_t subpass) const
    {
        std::vector<VkRenderingAttachmentInfo> colors;
        VkRenderingAttachmentInfo depthInfo{};
        bool hasDepth = false;

        for (const auto binding: subpasses.at(subpass).GetAttachmentBindings())
        {
            const auto att = GetAttachment(binding);
            if (!att || att->GetType() == RhiAttachment::Type::RenderPass)
                continue;

            const Target t = ResolveTarget(*att, swapchain);

            VkRenderingAttachmentInfo info{};
            info.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            info.imageView   = t.view;
            info.imageLayout = t.attachmentLayout;
            info.loadOp      = IsFirstUse(subpass, binding) ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
            info.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;

            if (t.depth)
            {
                info.clearValue.depthStencil = {0.0f, 0}; // reverse-Z
                depthInfo                    = info;
                hasDepth                     = true;
            } else
            {
                const auto c          = att->GetClearColor();
                info.clearValue.color = {c.r, c.g, c.b, c.a};
                colors.push_back(info);
            }
        }

        // Swapchain stages are clamped to the swapchain extent, others use their render area.
        const UVec2 ext = GetEffectiveExtent(swapchain);

        VkRenderingInfo ri{};
        ri.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
        ri.renderArea           = {.offset = {0, 0}, .extent = {ext.x, ext.y}};
        ri.layerCount           = 1;
        ri.colorAttachmentCount = static_cast<uint32_t>(colors.size());
        ri.pColorAttachments    = colors.data();
        ri.pDepthAttachment     = hasDepth ? &depthInfo : nullptr;
        // pStencilAttachment stays null: pipelines declare stencilAttachmentFormat = UNDEFINED and the
        // stencil aspect was never used (old renderpass: stencil loadOp/storeOp DONT_CARE).
        vkCmdBeginRendering(cmd, &ri);
    }

    void RhiRenderStage::EndSubpass(VkCommandBuffer cmd, const uint32_t subpass) const
    {
        vkCmdEndRendering(cmd);

        if (subpass + 1 >= subpasses.size())
            return;

        // Replaces the VkSubpassDependency between consecutive subpasses.
        VkMemoryBarrier2 mb{};
        mb.sType        = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
        mb.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        mb.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        mb.dstStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT |
                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        mb.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
                           VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                           VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT;

        VkDependencyInfo dep{};
        dep.sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers    = &mb;
        vkCmdPipelineBarrier2(cmd, &dep);
    }

    void RhiRenderStage::EndStage(VkCommandBuffer cmd, const RhiSwapchain &swapchain) const
    {
        std::vector<VkImageMemoryBarrier2> barriers;
        barriers.reserve(attachments.size());

        for (const auto &attachment: attachments)
        {
            if (attachment.GetType() == RhiAttachment::Type::RenderPass)
                continue;

            const Target t = ResolveTarget(attachment, swapchain);

            VkImageMemoryBarrier2 b{};
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            if (t.depth)
            {
                b.srcStageMask =
                        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
                b.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            } else
            {
                b.srcStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                b.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            }

            if (t.swapchain)
            {
                // Visibility to the presentation engine comes from the render-complete semaphore.
                b.dstStageMask  = VK_PIPELINE_STAGE_2_NONE;
                b.dstAccessMask = VK_ACCESS_2_NONE;
            } else
            {
                // Sampled by later stages' fragment shaders, compute passes, or transitioned by
                // passes that need GENERAL: be generous, this runs a handful of times per frame.
                b.dstStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
                b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
            }
            b.oldLayout           = t.attachmentLayout;
            b.newLayout           = t.finalLayout;
            b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image               = t.image;
            b.subresourceRange    = {t.aspect, 0, t.mipLevels, 0, 1};
            barriers.push_back(b);
        }

        if (barriers.empty())
            return;

        VkDependencyInfo dep{};
        dep.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.imageMemoryBarrierCount = static_cast<uint32_t>(barriers.size());
        dep.pImageMemoryBarriers    = barriers.data();
        vkCmdPipelineBarrier2(cmd, &dep);
    }
} // namespace SF::Engine
