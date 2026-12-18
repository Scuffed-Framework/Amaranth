#pragma once

#include <span>
#include <typeindex>
#include <vector>

#include <Assets/AssetPipeline.hpp>
#include <Gui/ImGui/ocornut/imgui.h>
#include <Math/Math.hpp>
#include <Rendering/RHI/Descriptors/BasicDescriptor.hpp> // Descriptor base (bind-group writes via GetBindEntry)
#include <Rendering/RHI/Device.hpp>

namespace Amaranth
{
    struct DragAndDropObjectTag;

    // TODO: IMAGES SHOULD NOT SERIALIZE, BITMAP SHOULD!
    /**
     * @brief A GPU image together with its sampler and default view, expressed purely in RHI terms.
     *
     * Knows nothing about Bitmap. It is built from an RHI::ImageDesc; pixels are uploaded afterwards with
     * UploadAndFinalize() (first upload, builds mips) or UploadLayers() (later overwrites).
     *
     * If the desc has a zero width or height, no GPU resources are created (deferred / empty image).
     *
     * Owns RHI handles (destroyed through the device's deferred-destruction queue, so in-flight frames are safe).
     * `layout` is the image's "resting layout": the state it is left in after construction/upload and the state
     * descriptor writes assume.
     */
    class Image : public Descriptor, public DragAndDropObjectTag
    {
        AMARANTH_RTTI_BASE(Image)
        friend class Bitmap;

    public:
        /**
         * @param desc Full description (type, extent, format, usage, samples, mips, layers, anisotropic, ...).
         *             samples / mipLevels / arrayLayers / extent.z of 0 are treated as 1. `components` of 0 is
         *             derived from the format.
         * @param filter Magnification/minification filter.
         * @param addressMode Addressing mode outside [0..1].
         * @param layout Resting layout.
         */
        Image(const RHI::ImageDesc &desc, RHI::ImageFilter filter, RHI::SamplerAddressMode addressMode,
              RHI::ImageLayout layout = RHI::ImageLayout::ShaderReadOnly);

        ~Image() override;

        Image(const Image &)            = delete;
        Image &operator=(const Image &) = delete;

        [[nodiscard]] const RHI::ImageDesc &GetDesc() const { return description; }
        [[nodiscard]] const Ui32Vec3 &GetExtent() const { return description.extent; }
        [[nodiscard]] Ui32Vec2 GetSize() const { return {description.extent.x, description.extent.y}; }
        [[nodiscard]] RHI::ImageFormat GetFormat() const { return description.format; }
        [[nodiscard]] uint32_t GetSamples() const { return description.samples; }
        [[nodiscard]] RHI::ImageUsageFlags GetUsage() const { return description.usage; }
        [[nodiscard]] uint32_t GetMipLevels() const { return description.mipLevels; }
        [[nodiscard]] uint32_t GetArrayLevels() const { return description.arrayLayers; }
        [[nodiscard]] uint32_t GetComponents() const { return description.components; }
        [[nodiscard]] RHI::ImageFilter GetFilter() const { return filter; }
        [[nodiscard]] RHI::SamplerAddressMode GetAddressMode() const { return addressMode; }
        [[nodiscard]] RHI::ImageLayout GetLayout() const { return layout; }
        [[nodiscard]] bool IsAnisotropic() const { return description.anisotropic; }
        [[nodiscard]] bool IsMipmap() const { return description.mipLevels > 1; }

        // RHI handles. (Raw Vulkan handles: VkInterop::NativeImage/NativeView/NativeSampler in VulkanInterop.hpp.)
        [[nodiscard]] RHI::RhiImage GetImage() const { return image; }
        [[nodiscard]] RHI::RhiSampler GetSampler() const { return sampler; }
        [[nodiscard]] RHI::RhiImageView GetView() const { return view; }
        [[nodiscard]] bool IsValid() const { return static_cast<bool>(image); }

        /// Bind group entry for this image. Storage images are bound in General; everything else in the resting
        /// layout. Combined image samplers and samplers carry this image's own sampler.
        [[nodiscard]] RHI::BindGroupEntry GetBindEntry(uint32_t binding, RHI::DescriptorType type) const override
        {
            RHI::BindGroupEntry e;
            e.binding = binding;
            e.type    = type;
            e.view    = view;
            e.sampler = sampler;
            e.layout  = type == RHI::DescriptorType::StorageImage ? RHI::ImageLayout::General : layout;
            return e;
        }

        void SetFilter(RHI::ImageFilter newFilter) { filter = newFilter; }
        void SetSamples(uint32_t value) { description.samples = value; }
        void SetMipMapLevels(uint32_t value) { description.mipLevels = value; }
        void SetArrayLayers(uint32_t value) { description.arrayLayers = value; }
        void SetLayout(RHI::ImageLayout newLayout) { layout = newLayout; }

        static uint32_t GetMipLevels(const Ui32Vec3 &extent);

        /// First candidate the device supports with `usage` (optimal tiling), or Undefined.
        static RHI::ImageFormat FindSupportedFormat(const std::vector<RHI::ImageFormat> &candidates,
                                                    RHI::ImageUsageFlags usage);

        static bool HasDepth(RHI::ImageFormat format) { return RHI::IsDepthFormat(format); }
        static bool HasStencil(RHI::ImageFormat format) { return RHI::HasStencilAspect(format); }

        /// Blocking one-shot layout transition (RHI path). For loading code; per-frame code records barriers.
        static void TransitionImageLayout(RHI::RhiImage image, RHI::ImageLayout src, RHI::ImageLayout dst,
                                          uint32_t mipLevels, uint32_t baseMipLevel, uint32_t layerCount,
                                          uint32_t baseArrayLayer);

        /// Records a barrier for `image` into an RHI command list using the legacy layout vocabulary.
        static void Barrier(RHI::CommandList &cmd, const Image &image, RHI::ImageLayout from, RHI::ImageLayout to,
                            uint32_t baseMip = 0, uint32_t mipCount = ~0u, uint32_t baseLayer = 0,
                            uint32_t layerCount = ~0u);

        /// First upload: tightly packed texels into mip 0 of [baseLayer, baseLayer + layerCount), then (if the image
        /// has more than one mip) generates the rest of the chain, and leaves every subresource in the resting layout.
        void UploadAndFinalize(std::span<const std::byte> texels, uint32_t layerCount, uint32_t baseLayer);

        /// Overwrites mip 0 of the given layers and returns them to the resting layout (no mip regeneration).
        void UploadLayers(std::span<const std::byte> texels, uint32_t layerCount, uint32_t baseLayer) const;

        /// Registers the image with ImGui. Call once the image holds its final contents.
        void GenerateTexId();

        [[nodiscard]] uint64_t GetTexID() const { return imguiTexId; }

        static void EnsureReflected()
        {
            static bool reflected = []
            {
                auto &ctx = Reflection::SerializeContext::Instance();
                ctx.Class<Image>()
                        ->Version(1)
                        ->Field("filter", &Image::filter)
                        ->Field("addressMode", &Image::addressMode)
                        ->Field("layout", &Image::layout);
                return true;
            }();
            (void) reflected;
        }

    protected:
        RHI::ImageDesc description;
        RHI::ImageFilter filter;
        RHI::SamplerAddressMode addressMode;
        RHI::ImageLayout layout;
        RHI::RhiImage image{};
        RHI::RhiSampler sampler{};
        RHI::RhiImageView view{};

        uint64_t imguiTexId = {};

        /// Creates image + sampler + default view from `description`.
        /// Throws std::runtime_error with the RHI result on failure.
        void CreateGpuResources();
        void ReleaseGpuResources();

        /// Moves the whole image from Undefined into the resting layout. For images created without upload.
        void InitializeLayout() const;
    };

    class Cubemap : public Image
    {
    public:
        /// `desc.type` is forced to Cube and `arrayLayers` to 6.
        explicit Cubemap(const RHI::ImageDesc &desc, RHI::ImageFilter filter = RHI::ImageFilter::Linear,
                         RHI::SamplerAddressMode addressMode = RHI::SamplerAddressMode::ClampToEdge,
                         RHI::ImageLayout layout             = RHI::ImageLayout::ShaderReadOnly);

        /// Convenience: square faces of `extent`.
        explicit Cubemap(const Ui32Vec2 &extent, RHI::ImageFormat format = RHI::ImageFormat::RGBA8Unorm,
                         RHI::ImageLayout layout             = RHI::ImageLayout::ShaderReadOnly,
                         RHI::ImageUsageFlags usage          = RHI::ImageUsageFlags::ColorAttachment |
                                                               RHI::ImageUsageFlags::Storage,
                         RHI::ImageFilter filter             = RHI::ImageFilter::Linear,
                         RHI::SamplerAddressMode addressMode = RHI::SamplerAddressMode::ClampToEdge,
                         uint32_t samples = 1, bool anisotropic = false, bool mipmap = false);

        /// `layerCount` 0 = every face.
        void SetPixels(const uint8_t *pixels, uint32_t layerCount = 0, uint32_t baseArrayLayer = 0) const;
    };

    class Image2d : public Image
    {
        AMARANTH_RTTI(Image2d, Image)
    public:
        /// `desc.type` is forced to Image2D, `extent.z` to 1, and the transfer/sampled usage bits are added.
        explicit Image2d(const RHI::ImageDesc &desc, RHI::ImageFilter filter = RHI::ImageFilter::Linear,
                         RHI::SamplerAddressMode addressMode = RHI::SamplerAddressMode::ClampToEdge,
                         RHI::ImageLayout layout             = RHI::ImageLayout::ShaderReadOnly);

        /// Empty image with no GPU resources (zero extent). The mip count is unknown until an extent is, so
        /// `mipmap` is not used here.
        explicit Image2d(RHI::ImageFilter filter             = RHI::ImageFilter::Linear,
                         RHI::SamplerAddressMode addressMode = RHI::SamplerAddressMode::Repeat,
                         uint32_t arrayLayers = 0, bool anisotropic = true, bool mipmap = true);

        explicit Image2d(const Ui32Vec2 &extent, RHI::ImageFormat format = RHI::ImageFormat::RGBA8Unorm,
                         RHI::ImageLayout layout             = RHI::ImageLayout::ShaderReadOnly,
                         RHI::ImageUsageFlags usage          = RHI::ImageUsageFlags::ColorAttachment |
                                                               RHI::ImageUsageFlags::Storage,
                         RHI::ImageFilter filter             = RHI::ImageFilter::Linear,
                         RHI::SamplerAddressMode addressMode = RHI::SamplerAddressMode::ClampToEdge,
                         uint32_t arrayLayers = 0, uint32_t samples = 1, bool anisotropic = false, bool mipmap = false);

        void SetPixels(const uint8_t *pixels, uint32_t layerCount, uint32_t baseArrayLayer) const;

        [[nodiscard]] std::type_index GetTypeIndex() const { return typeid(Image2d); }
    };

    class Image3d : public Image
    {
        AMARANTH_RTTI(Image3d, Image)
    public:
        /// `desc.type` is forced to Image3D, `arrayLayers` to 1. `desc.voxelSize` is the bytes per voxel for uploads.
        explicit Image3d(const RHI::ImageDesc &desc, RHI::ImageFilter filter = RHI::ImageFilter::Linear,
                         RHI::SamplerAddressMode addressMode = RHI::SamplerAddressMode::ClampToEdge,
                         RHI::ImageLayout layout             = RHI::ImageLayout::ShaderReadOnly);

        Image3d(const Ui32Vec3 &extent, RHI::ImageFormat format = RHI::ImageFormat::RGBA8Unorm,
                RHI::ImageLayout layout             = RHI::ImageLayout::ShaderReadOnly,
                RHI::ImageUsageFlags usage          = RHI::ImageUsageFlags::Sampled | RHI::ImageUsageFlags::Storage,
                RHI::ImageFilter filter             = RHI::ImageFilter::Linear,
                RHI::SamplerAddressMode addressMode = RHI::SamplerAddressMode::ClampToEdge, uint32_t samples = 1,
                bool anisotropic = false, bool mipmap = false);

        Image3d(const Ui32Vec3 &extent, const uint8_t *voxels, size_t voxelSizeBytes,
                RHI::ImageFormat format             = RHI::ImageFormat::RGBA8Unorm,
                RHI::ImageLayout layout             = RHI::ImageLayout::ShaderReadOnly,
                RHI::ImageUsageFlags usage          = RHI::ImageUsageFlags::Sampled | RHI::ImageUsageFlags::Storage,
                RHI::ImageFilter filter             = RHI::ImageFilter::Linear,
                RHI::SamplerAddressMode addressMode = RHI::SamplerAddressMode::ClampToEdge, uint32_t samples = 1,
                bool anisotropic = false, bool mipmap = false);

        void SetPixels3D(const uint8_t *voxels, size_t voxelSizeBytes) const;

        [[nodiscard]] std::type_index GetTypeIndex() const { return typeid(Image3d); }

    private:
        void Upload(const uint8_t *voxels, size_t voxelSize) const;
    };

    class ImageDepth : public Image
    {
        AMARANTH_RTTI(ImageDepth, Image)
    public:
        [[nodiscard]] std::type_index GetTypeIndex() const { return typeid(ImageDepth); }
        /// Picks the best supported depth(-stencil) format; throws if none is available.
        explicit ImageDepth(const Ui32Vec2 &extent, uint32_t samples = 1);
    };

    /// A 1D image is stored as an Nx1 2D image.
    class Image1d : public Image
    {
        AMARANTH_RTTI(Image1d, Image)
    public:
        [[nodiscard]] std::type_index GetTypeIndex() const { return typeid(Image1d); }

        explicit Image1d(const RHI::ImageDesc &desc, RHI::ImageFilter filter = RHI::ImageFilter::Linear,
                         RHI::SamplerAddressMode addressMode = RHI::SamplerAddressMode::ClampToEdge,
                         RHI::ImageLayout layout             = RHI::ImageLayout::ShaderReadOnly);

        explicit Image1d(const uint32_t &extent, RHI::ImageFormat format = RHI::ImageFormat::RGBA8Unorm,
                         uint32_t samples = 1);
    };

} // namespace Amaranth
