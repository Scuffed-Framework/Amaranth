#include "Image.hpp"

namespace SF::Engine
{
    namespace
    {
        constexpr RHI::ImageUsageFlags kCubeUsage =
                RHI::ImageUsageFlags::TransferSrc | RHI::ImageUsageFlags::TransferDst | RHI::ImageUsageFlags::Sampled;

        RHI::ImageDesc PrepareCube(RHI::ImageDesc d)
        {
            d.type        = RHI::ImageType::Cube;
            d.extent.z    = 1;
            d.arrayLayers = 6;
            d.usage       = d.usage | kCubeUsage;
            return d;
        }
    } // namespace

    Cubemap::Cubemap(const RHI::ImageDesc &desc, RHI::ImageFilter filter, RHI::SamplerAddressMode addressMode,
                     RHI::ImageLayout layout) : Image(PrepareCube(desc), filter, addressMode, layout)
    {
    }

    Cubemap::Cubemap(const Ui32Vec2 &extent, RHI::ImageFormat format, RHI::ImageLayout layout,
                     RHI::ImageUsageFlags usage, RHI::ImageFilter filter, RHI::SamplerAddressMode addressMode,
                     uint32_t samples, bool anisotropic, bool mipmap) :
        Cubemap(
                [&]
                {
                    RHI::ImageDesc d;
                    d.extent      = {extent.x, extent.y, 1};
                    d.format      = format;
                    d.usage       = usage;
                    d.samples     = samples;
                    d.mipLevels   = mipmap ? Image::GetMipLevels({extent.x, extent.y, 1}) : 1;
                    d.anisotropic = anisotropic;
                    return d;
                }(),
                filter, addressMode, layout)
    {
    }

    void Cubemap::SetPixels(const uint8_t *pixels, uint32_t layerCount, uint32_t baseArrayLayer) const
    {
        if (layerCount == 0)
            layerCount = description.arrayLayers;
        const size_t bytes =
                static_cast<size_t>(description.extent.x) * description.extent.y * description.components * layerCount;
        UploadLayers(std::span(reinterpret_cast<const std::byte *>(pixels), bytes), layerCount, baseArrayLayer);
    }
} // namespace SF::Engine
