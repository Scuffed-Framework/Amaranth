#include "Image.hpp"

#include <algorithm>
#include <bit>
#include <stdexcept>
#include <string>

#include <Engine/Engine.hpp>
#include <Rendering/RHI/ImGuiBridge.hpp>
#include <Rendering/RHI/LayoutUtil.hpp>

namespace SF::Engine
{
    namespace
    {
        constexpr float kMaxAnisotropy = 16.0f;

        constexpr RHI::ImageUsageFlags kAlwaysUsage1d =
                RHI::ImageUsageFlags::TransferSrc | RHI::ImageUsageFlags::TransferDst | RHI::ImageUsageFlags::Sampled;

        [[noreturn]] void Fail(const char *what, RHI::Result r)
        {
            throw std::runtime_error(std::string(what) + ": " + RHI::ToString(r));
        }

        /// Bytes needed for `layers` tightly packed layers of an extent in `format`, or 0 when unknown (compressed).
        uint64_t ExpectedBytes(const Ui32Vec3 &extent, RHI::ImageFormat format, uint32_t layers)
        {
            if (RHI::IsCompressedFormat(format))
                return 0;
            return static_cast<uint64_t>(extent.x) * extent.y * extent.z * RHI::FormatBytesPerPixel(format) * layers;
        }
    } // namespace

    // ================================================================ lifetime
    Image::Image(const RHI::ImageDesc &desc, RHI::ImageFilter filter, RHI::SamplerAddressMode addressMode,
                 RHI::ImageLayout layout) : description(desc), filter(filter), addressMode(addressMode), layout(layout)
    {
        description.extent.z    = std::max(1u, description.extent.z);
        description.samples     = std::max(1u, description.samples);
        description.mipLevels   = std::max(1u, description.mipLevels);
        description.arrayLayers = std::max(1u, description.arrayLayers);
        if (description.components == 0 && description.format != RHI::ImageFormat::Undefined &&
            !RHI::IsCompressedFormat(description.format))
            description.components = RHI::FormatBytesPerPixel(description.format);

        if (description.extent.x == 0 || description.extent.y == 0)
            return; // empty image: no GPU resources

        try
        {
            CreateGpuResources();
            InitializeLayout();
        } catch (...)
        {
            ReleaseGpuResources(); // the destructor does not run when a constructor throws
            throw;
        }
    }

    Image::~Image() { ReleaseGpuResources(); }

    void Image::ReleaseGpuResources()
    {
        // Destruction is deferred inside the device, so frames still in flight keep working. The renderer clears the
        // main device before destroying it, which makes static-lifetime images safe at shutdown.
        if (RHI::HasMainDevice())
        {
            RHI::Device &dev = RHI::MainDevice();
            if (view)
                dev.Destroy(view);
            if (sampler)
                dev.Destroy(sampler);
            if (image)
                dev.Destroy(image);
        }
        view    = {};
        sampler = {};
        image   = {};
    }

    void Image::CreateGpuResources()
    {
        RHI::Device &dev = RHI::MainDevice();

        auto img = dev.CreateImage(description);
        if (!img)
            Fail("Image creation failed", img.error());
        image = *img;

        RHI::SamplerDesc sd;
        sd.magFilter = filter;
        sd.minFilter = filter;
        sd.mipmap    = RHI::MipmapMode::Linear;
        sd.u = sd.v = sd.w = addressMode;
        sd.maxAnisotropy   = description.anisotropic ? kMaxAnisotropy : 1.0f; // the device clamps to its limit
        sd.minLod          = 0.0f;
        sd.maxLod          = static_cast<float>(description.mipLevels);
        sd.border          = RHI::BorderColor::OpaqueWhite;
        auto smp           = dev.CreateSampler(sd);
        if (!smp)
            Fail("Sampler creation failed", smp.error());
        sampler = *smp;

        RHI::ImageViewDesc vd;
        vd.image = image;
        auto v   = dev.CreateImageView(vd);
        if (!v)
            Fail("Image view creation failed", v.error());
        view = *v;
    }

    void Image::InitializeLayout() const
    {
        if (!image || layout == RHI::ImageLayout::Undefined)
            return;
        TransitionImageLayout(image, RHI::ImageLayout::Undefined, layout, description.mipLevels, 0,
                              description.arrayLayers, 0);
    }

    void Image::GenerateTexId() { imguiTexId = RHI::ImGuiBridge::Add(sampler, view, layout); }

    // ================================================================ upload
    void Image::UploadAndFinalize(std::span<const std::byte> texels, uint32_t layerCount, uint32_t baseLayer)
    {
        if (!image)
            return;
        RHI::Device &dev = RHI::MainDevice();

        const Ui32Vec3 &size = description.extent;
        if (const uint64_t need = ExpectedBytes(size, description.format, layerCount); need && texels.size() < need)
        {
            Log::Error("Image upload: {} bytes supplied but {} are required for {}x{}x{} x{} layers of {}",
                       texels.size(), need, size.x, size.y, size.z, layerCount, RHI::ToString(description.format));
            InitializeLayout(); // still leave the image in a defined state
            return;
        }

        RHI::BufferImageCopy region;
        region.bufferOffset = 0;
        region.mip          = 0;
        region.baseLayer    = baseLayer;
        region.layerCount   = layerCount;
        region.imageOffset  = {0, 0, 0};
        region.imageExtent  = {size.x, size.y, size.z};

        const uint32_t mips           = description.mipLevels;
        const uint32_t layers         = description.arrayLayers;
        const bool generateMips       = mips > 1;
        const RHI::ResourceState rest = RHI::StateFromLayout(layout);

        // UploadImage moves the uploaded subresource Undefined -> CopyDest -> final state.
        const RHI::ResourceState afterUpload = generateMips ? RHI::ResourceState::CopyDest : rest;
        if (const RHI::Result r = dev.UploadImage(image, region, texels, afterUpload); RHI::Failed(r))
        {
            Log::Error("Image upload failed: {}", RHI::ToString(r));
            return;
        }

        if (generateMips)
        {
            dev.ExecuteImmediate(RHI::QueueType::Graphics,
                                 [&](RHI::CommandList &cmd)
                                 {
                                     // GenerateMips wants every mip in CopyDest and leaves every mip in CopySource.
                                     RHI::ImageBarrier toDst;
                                     toDst.image  = image;
                                     toDst.before = RHI::ResourceState::Undefined;
                                     toDst.after  = RHI::ResourceState::CopyDest;
                                     toDst.range  = {1, mips - 1, 0, layers};
                                     cmd.Barrier(std::span<const RHI::ImageBarrier>(&toDst, 1));

                                     cmd.GenerateMips(image);

                                     if (rest != RHI::ResourceState::Undefined)
                                     {
                                         RHI::ImageBarrier toRest;
                                         toRest.image  = image;
                                         toRest.before = RHI::ResourceState::CopySource;
                                         toRest.after  = rest;
                                         toRest.range  = {0, mips, 0, layers};
                                         cmd.Barrier(std::span<const RHI::ImageBarrier>(&toRest, 1));
                                     }
                                 });
        } else if (mips > 1)
        {
            // Unreachable while generateMips == (mips > 1); kept for clarity if that ever changes.
            TransitionImageLayout(image, RHI::ImageLayout::Undefined, layout, mips - 1, 1, layers, 0);
        }
    }

    void Image::UploadLayers(std::span<const std::byte> texels, uint32_t layerCount, uint32_t baseLayer) const
    {
        if (!image)
            return;
        const Ui32Vec3 &size = description.extent;
        if (const uint64_t need = ExpectedBytes(size, description.format, layerCount); need && texels.size() < need)
        {
            Log::Error("Image::UploadLayers: {} bytes supplied but {} are required", texels.size(), need);
            return;
        }

        RHI::BufferImageCopy region;
        region.mip         = 0;
        region.baseLayer   = baseLayer;
        region.layerCount  = layerCount;
        region.imageOffset = {0, 0, 0};
        region.imageExtent = {size.x, size.y, size.z};
        if (const RHI::Result r = RHI::MainDevice().UploadImage(image, region, texels, RHI::StateFromLayout(layout));
            RHI::Failed(r))
            Log::Error("Image::UploadLayers failed: {}", RHI::ToString(r));
    }

    // ================================================================ layout helpers
    void Image::TransitionImageLayout(RHI::RhiImage image, RHI::ImageLayout src, RHI::ImageLayout dst,
                                      uint32_t mipLevels, uint32_t baseMipLevel, uint32_t layerCount,
                                      uint32_t baseArrayLayer)
    {
        if (!image || src == dst || dst == RHI::ImageLayout::Undefined)
            return;

        RHI::ImageBarrier b;
        b.image  = image;
        b.before = RHI::StateFromLayout(src);
        b.after  = RHI::StateFromLayout(dst);
        b.range  = {baseMipLevel, mipLevels, baseArrayLayer, layerCount};

        const RHI::Result r =
                RHI::MainDevice().ExecuteImmediate(RHI::QueueType::Graphics, [&](RHI::CommandList &cmd)
                                                   { cmd.Barrier(std::span<const RHI::ImageBarrier>(&b, 1)); });
        if (RHI::Failed(r))
            Log::Error("TransitionImageLayout failed: {}", RHI::ToString(r));
    }

    void Image::Barrier(RHI::CommandList &cmd, const Image &img, RHI::ImageLayout from, RHI::ImageLayout to,
                        uint32_t baseMip, uint32_t mipCount, uint32_t baseLayer, uint32_t layerCount)
    {
        RHI::ImageBarrier b;
        b.image  = img.GetImage();
        b.before = RHI::StateFromLayout(from);
        b.after  = RHI::StateFromLayout(to);
        b.range  = {baseMip, mipCount, baseLayer, layerCount};
        cmd.Barrier(std::span<const RHI::ImageBarrier>(&b, 1));
    }

    uint32_t Image::GetMipLevels(const Ui32Vec3 &extent)
    {
        return static_cast<uint32_t>(std::bit_width(std::max(extent.x, std::max(extent.y, extent.z))));
    }

    RHI::ImageFormat Image::FindSupportedFormat(const std::vector<RHI::ImageFormat> &candidates,
                                                RHI::ImageUsageFlags usage)
    {
        RHI::Device &dev = RHI::MainDevice();
        for (const RHI::ImageFormat f: candidates)
            if (dev.SupportsFormat(f, usage))
                return f;
        return RHI::ImageFormat::Undefined;
    }

    // ================================================================ Image1d
    Image1d::Image1d(const RHI::ImageDesc &desc, RHI::ImageFilter filter, RHI::SamplerAddressMode addressMode,
                     RHI::ImageLayout layout) :
        Image(
                [&]
                {
                    RHI::ImageDesc d = desc;
                    d.type           = RHI::ImageType::Image2D; // a 1D image is an Nx1 2D image
                    d.extent.y       = std::max(1u, d.extent.y);
                    d.usage          = d.usage | kAlwaysUsage1d;
                    return d;
                }(),
                filter, addressMode, layout)
    {
    }

    Image1d::Image1d(const uint32_t &extent, RHI::ImageFormat format, uint32_t samples) :
        Image1d(
                [&]
                {
                    RHI::ImageDesc d;
                    d.type        = RHI::ImageType::Image2D;
                    d.extent      = {extent, 1, 1};
                    d.format      = format;
                    d.usage       = RHI::ImageUsageFlags::DepthStencil | RHI::ImageUsageFlags::Sampled;
                    d.samples     = samples;
                    d.mipLevels   = 1;
                    d.arrayLayers = 1;
                    d.anisotropic = false;
                    return d;
                }(),
                RHI::ImageFilter::Nearest, RHI::SamplerAddressMode::ClampToEdge,
                RHI::ImageLayout::DepthStencilAttachment)
    {
    }

} // namespace SF::Engine
