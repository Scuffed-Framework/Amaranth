#pragma once

#include <Math/Vector.hpp>
#include <Rendering/RHI/Renderpass/FrameBuffer.hpp>
#include <Rendering/RHI/Renderpass/RhiRenderpass.hpp>
#include <Rendering/RHI/Renderpass/RhiSwapchain.hpp>
#include <Rendering/Visuals/Material/Color/Color.hpp>
#include <map>

namespace SF::Engine
{

    /**
     * @brief Class that represents an attachment in a renderpass.
     */
    class RhiAttachment
    {
    public:
        enum class Type
        {
            Image,
            Depth,
            Swapchain,
            RenderPass // For user-specified fullscreen effects in the future
        };

        /**
         * Creates a new attachment that represents a object in the render pipeline.
         * @param binding The index the attachment is bound to in the renderpass.
         * @param name The unique name given to the object for all renderpasses.
         * @param type The attachment type this represents.
         * @param multisampled If this attachment is multisampled.
         * @param format The format that will be created (only applies to type ATTACHMENT_IMAGE).
         * @param clearColor The Color to clear to before rendering to it.
         */
        RhiAttachment(uint32_t binding, std::string name, Type type, bool multisampled = false,
                      VkFormat format = VK_FORMAT_R8G8B8A8_UNORM, const Color &clearColor = Color::Black) :
            binding(binding), name(std::move(name)), type(type), multisampled(multisampled), format(format),
            clearColor(clearColor)
        {
        }

        [[nodiscard]] uint32_t GetBinding() const { return binding; }
        [[nodiscard]] const std::string &GetName() const { return name; }
        [[nodiscard]] Type GetType() const { return type; }
        [[nodiscard]] bool IsMultisampled() const { return multisampled; }
        [[nodiscard]] VkFormat GetFormat() const { return format; }
        [[nodiscard]] const Color &GetClearColor() const { return clearColor; }

    private:
        uint32_t binding;
        std::string name;
        Type type;
        bool multisampled;
        VkFormat format;
        Color clearColor;
    };

    class RhiSubpassType
    {
    public:
        RhiSubpassType(uint32_t binding, std::vector<uint32_t> attachmentBindings) :
            binding(binding), attachmentBindings(move(attachmentBindings))
        {
        }

        [[nodiscard]] uint32_t GetBinding() const { return binding; }
        [[nodiscard]] const std::vector<uint32_t> &GetAttachmentBindings() const { return attachmentBindings; }

    private:
        uint32_t binding;
        std::vector<uint32_t> attachmentBindings;
    };

    class RhiRenderArea
    {
    public:
        explicit RhiRenderArea(const UVec2 &extent = {}, const IVec2 &offset = {}) : extent(extent), offset(offset) {}

        bool operator==(const RhiRenderArea &rhs) const { return extent == rhs.extent && offset == rhs.offset; }

        bool operator!=(const RhiRenderArea &rhs) const { return !operator==(rhs); }

        [[nodiscard]] const UVec2 &GetExtent() const { return extent; }
        void SetExtent(const UVec2 &extent) { this->extent = extent; }

        [[nodiscard]] const IVec2 &GetOffset() const { return offset; }
        void SetOffset(const IVec2 &offset) { this->offset = offset; }

        /**
         * Gets the aspect ratio between the render stages width and height.
         * @return The aspect ratio.
         */
        [[nodiscard]] float GetAspectRatio() const { return aspectRatio; }
        void SetAspectRatio(float aspectRatio) { this->aspectRatio = aspectRatio; }

    private:
        UVec2 extent;
        IVec2 offset;
        float aspectRatio = 1.0f;
    };

    class RhiViewport
    {
    public:
        RhiViewport() = default;

        explicit RhiViewport(const UVec2 &size) : size(size) {}

        [[nodiscard]] const Vec2 &GetScale() const { return scale; }
        void SetScale(const Vec2 &scale) { this->scale = scale; }

        [[nodiscard]] const std::optional<UVec2> &GetSize() const { return size; }
        void SetSize(const std::optional<UVec2> &size) { this->size = size; }

        [[nodiscard]] const IVec2 &GetOffset() const { return offset; }
        void SetOffset(const IVec2 &offset) { this->offset = offset; }

    private:
        Vec2 scale = {1.0f, 1.0f};
        std::optional<UVec2> size;
        IVec2 offset{};
    };

    class RhiRenderStage
    {
        friend class RenderSystem;

    public:
        explicit RhiRenderStage(std::vector<RhiAttachment> images = {}, std::vector<RhiSubpassType> subpasses = {},
                                const RhiViewport &viewport = RhiViewport());

        void Update();
        void Rebuild(const RhiSwapchain &swapchain);

        /**
         * Extent used for this stage's framebuffer, render area and viewport. Equal to the stage's
         * render area extent, except stages that write the swapchain use the swapchain's extent
         * exactly (the surface dictates it, and during a live resize it can differ from the window
         * size). Rebuild() and StartRenderpass() must both use this.
         */
        [[nodiscard]] UVec2 GetEffectiveExtent(const RhiSwapchain &swapchain) const;

        [[nodiscard]] std::optional<RhiAttachment> GetAttachment(const std::string &name) const;
        [[nodiscard]] std::optional<RhiAttachment> GetAttachment(uint32_t binding) const;
        [[nodiscard]] const Descriptor *GetDescriptor(const std::string &name) const;
        [[nodiscard]] const std::vector<RhiAttachment> &GetAttachments() const { return attachments; }
        [[nodiscard]] const std::vector<RhiSubpassType> &GetSubpasses() const { return subpasses; }

        /**
         * Attachment formats a pipeline built for `subpass` of this stage must declare
         * (VkPipelineRenderingCreateInfo). Colour formats are in attachment-binding order within the
         * subpass, i.e. fragment output location order. Requires Rebuild() to have run when the
         * subpass has a depth attachment (the depth format is picked at image creation).
         */
        struct SubpassFormats
        {
            std::vector<VkFormat> color;
            VkFormat depth = VK_FORMAT_UNDEFINED;
        };
        [[nodiscard]] SubpassFormats GetSubpassFormats(uint32_t subpass) const;

        // ---- Dynamic rendering recording (replaces vkCmdBeginRenderPass/NextSubpass/EndRenderPass) ----
        //
        // Reproduces the old VkRenderPass contract exactly so no pass has to change:
        //   BeginStage : every attachment UNDEFINED -> *_ATTACHMENT_OPTIMAL (contents discarded; the
        //                old initialLayout was UNDEFINED)
        //   BeginSubpass: vkCmdBeginRendering; an attachment is CLEARED in the first subpass that
        //                uses it and LOADed in later ones (old loadOp CLEAR semantics)
        //   EndSubpass : vkCmdEndRendering + a barrier to the next subpass (old subpass dependency)
        //   EndStage   : colour -> SHADER_READ_ONLY, depth -> DEPTH_STENCIL_READ_ONLY,
        //                swapchain -> PRESENT_SRC (old finalLayouts)
        void BeginStage(VkCommandBuffer cmd, const RhiSwapchain &swapchain) const;
        void BeginSubpass(VkCommandBuffer cmd, const RhiSwapchain &swapchain, uint32_t subpass) const;
        void EndSubpass(VkCommandBuffer cmd, uint32_t subpass) const;
        void EndStage(VkCommandBuffer cmd, const RhiSwapchain &swapchain) const;

        RhiViewport &GetViewport() { return viewport; }
        void SetViewport(const RhiViewport &viewport) { this->viewport = viewport; }

        /**
         * Gets the render stage viewport.
         * @return The render stage viewport.
         */
        [[nodiscard]] const RhiRenderArea &GetRenderArea() const { return renderArea; }

        /**
         * Gets if the width or height has changed between the last update and now.
         * @return If the width or height has changed.
         */
        [[nodiscard]] bool IsOutOfDate() const { return outOfDate; }

        [[nodiscard]] const ImageDepth *GetDepthStencil() const { return depthStencil.get(); }
        [[nodiscard]] const Framebuffer *GetFramebuffer() const { return framebuffer.get(); }
        [[nodiscard]] const std::vector<VkClearValue> &GetClearValues() const { return clearValues; }
        [[nodiscard]] uint32_t GetAttachmentCount(uint32_t subpass) const { return subpassAttachmentCount[subpass]; }
        [[nodiscard]] bool HasDepth() const { return depthAttachment.has_value(); }
        [[nodiscard]] bool HasSwapchain() const { return swapchainAttachment.has_value(); }
        [[nodiscard]] bool IsMultisampled(uint32_t subpass) const { return subpassMultisampled[subpass]; }

    private:
        struct Target
        {
            VkImage image                  = VK_NULL_HANDLE;
            VkImageView view               = VK_NULL_HANDLE;
            VkImageAspectFlags aspect      = VK_IMAGE_ASPECT_COLOR_BIT;
            uint32_t mipLevels             = 1;
            VkImageLayout attachmentLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            VkImageLayout finalLayout      = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            bool depth                     = false;
            bool swapchain                 = false;
        };

        [[nodiscard]] Target ResolveTarget(const RhiAttachment &attachment, const RhiSwapchain &swapchain) const;
        [[nodiscard]] bool IsFirstUse(uint32_t subpass, uint32_t binding) const;

        std::vector<RhiAttachment> attachments;
        std::vector<RhiSubpassType> subpasses;

        RhiViewport viewport;

        std::unique_ptr<ImageDepth> depthStencil;
        std::unique_ptr<Framebuffer> framebuffer;

        std::map<std::string, const Descriptor *> descriptors;

        std::vector<VkClearValue> clearValues;
        std::vector<uint32_t> subpassAttachmentCount;
        std::optional<RhiAttachment> depthAttachment;
        std::optional<RhiAttachment> swapchainAttachment;
        std::vector<bool> subpassMultisampled;

        RhiRenderArea renderArea;
        bool outOfDate = false;
    };
} // namespace SF::Engine
