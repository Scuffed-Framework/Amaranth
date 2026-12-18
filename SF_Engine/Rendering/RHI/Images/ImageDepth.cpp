#include "Image.hpp"

#include <stdexcept>
#include <vector>

namespace SF::Engine
{
    namespace
    {
        const std::vector TRY_FORMATS = {RHI::ImageFormat::D32FloatS8Uint, RHI::ImageFormat::D32Float,
                                         RHI::ImageFormat::D24UnormS8Uint, RHI::ImageFormat::D16Unorm};

        RHI::ImageDesc MakeDepthDesc(const Ui32Vec2 &extent, uint32_t samples)
        {
            constexpr RHI::ImageUsageFlags usage = RHI::ImageUsageFlags::DepthStencil | RHI::ImageUsageFlags::Sampled;

            const RHI::ImageFormat format = Image::FindSupportedFormat(TRY_FORMATS, usage);
            if (format == RHI::ImageFormat::Undefined)
                throw std::runtime_error("No depth stencil format could be selected");

            RHI::ImageDesc d;
            d.type        = RHI::ImageType::Image2D;
            d.extent      = {extent.x, extent.y, 1};
            d.format      = format;
            d.usage       = usage;
            d.samples     = samples;
            d.mipLevels   = 1;
            d.arrayLayers = 1;
            d.anisotropic = false;
            return d;
        }
    } // namespace

    ImageDepth::ImageDepth(const Ui32Vec2 &extent, const uint32_t samples) :
        Image(MakeDepthDesc(extent, samples), RHI::ImageFilter::Nearest, RHI::SamplerAddressMode::ClampToEdge,
              RHI::ImageLayout::DepthStencilAttachment)
    {
    }
} // namespace SF::Engine
