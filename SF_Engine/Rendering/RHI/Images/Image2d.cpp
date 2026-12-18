#include "Image.hpp"

#include <algorithm>

namespace SF::Engine
{
    namespace
    {
        constexpr RHI::ImageUsageFlags kAlwaysUsage =
                RHI::ImageUsageFlags::TransferSrc | RHI::ImageUsageFlags::TransferDst | RHI::ImageUsageFlags::Sampled;

        RHI::ImageDesc Prepare2D(RHI::ImageDesc d)
        {
            d.type     = RHI::ImageType::Image2D;
            d.extent.z = 1;
            d.usage    = d.usage | kAlwaysUsage;
            return d;
        }

        RHI::ImageDesc Make2D(const Ui32Vec2 &extent, RHI::ImageFormat format, RHI::ImageUsageFlags usage,
                              uint32_t samples, uint32_t arrayLayers, bool anisotropic, bool mipmap)
        {
            RHI::ImageDesc d;
            d.type        = RHI::ImageType::Image2D;
            d.extent      = {extent.x, extent.y, 1};
            d.format      = format;
            d.usage       = usage;
            d.samples     = samples;
            d.arrayLayers = std::max(1u, arrayLayers);
            d.mipLevels   = mipmap ? Image::GetMipLevels(d.extent) : 1;
            d.anisotropic = anisotropic;
            return d;
        }
    } // namespace

    Image2d::Image2d(const RHI::ImageDesc &desc, RHI::ImageFilter filter, RHI::SamplerAddressMode addressMode,
                     RHI::ImageLayout layout) : Image(Prepare2D(desc), filter, addressMode, layout)
    {
    }

    Image2d::Image2d(RHI::ImageFilter filter, RHI::SamplerAddressMode addressMode, uint32_t arrayLayers,
                     bool anisotropic, bool /*mipmap*/) :
        Image2d(Make2D({0, 0}, RHI::ImageFormat::RGBA8Unorm, kAlwaysUsage, 1, arrayLayers, anisotropic, false), filter,
                addressMode, RHI::ImageLayout::ShaderReadOnly)
    {
    }

    Image2d::Image2d(const Ui32Vec2 &extent, RHI::ImageFormat format, RHI::ImageLayout layout,
                     RHI::ImageUsageFlags usage, RHI::ImageFilter filter, RHI::SamplerAddressMode addressMode,
                     uint32_t arrayLayers, uint32_t samples, bool anisotropic, bool mipmap) :
        Image2d(Make2D(extent, format, usage, samples, arrayLayers, anisotropic, mipmap), filter, addressMode, layout)
    {
    }

    void Image2d::SetPixels(const uint8_t *pixels, const uint32_t layerCount, const uint32_t baseArrayLayer) const
    {
        const size_t bytes =
                static_cast<size_t>(description.extent.x) * description.extent.y * description.components * layerCount;
        UploadLayers(std::span(reinterpret_cast<const std::byte *>(pixels), bytes), layerCount, baseArrayLayer);
    }
} // namespace SF::Engine
