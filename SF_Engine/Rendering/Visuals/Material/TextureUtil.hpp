#pragma once

#include <cstdint>
#include <memory>

#include <Assets/Bitmaps/Bitmap.hpp>
#include <Rendering/RHI/Images/Image.hpp>
#include <Rendering/RHI/Images/ImageInternal.hpp>

namespace SF::Engine
{
    /// The GPU image behind a Bitmap (built by Bitmap::EnsureLoaded), or null if it has none yet.
    [[nodiscard]] inline const Image *GpuTexture(const std::shared_ptr<Bitmap> &bitmap)
    {
        if (!bitmap)
            return nullptr;
        if (!bitmap->texture || !bitmap->texture->IsValid())
            bitmap->EnsureLoaded();
        return (bitmap->texture && bitmap->texture->IsValid()) ? bitmap->texture.get() : nullptr;
    }

    /// A 1x1 RGBA8 (unorm) sampled image, fully uploaded. Used as the "no texture" fallback so shaders never see an
    /// unbound sampled image.
    [[nodiscard]] inline std::shared_ptr<Image2d> Make1x1Image(const uint8_t r, const uint8_t g, const uint8_t b,
                                                               const uint8_t a)
    {
        Bitmap bitmap(Ui32Vec3{1, 1, 1}, 4u);
        uint8_t *p = bitmap.GetData().get();
        p[0]       = r;
        p[1]       = g;
        p[2]       = b;
        p[3]       = a;
        return detail::MakeImage2d(bitmap, RHI::ImageFormat::RGBA8Unorm, RHI::ImageLayout::ShaderReadOnly,
                                   RHI::ImageUsageFlags::Sampled | RHI::ImageUsageFlags::TransferDst,
                                   RHI::ImageFilter::Nearest, RHI::SamplerAddressMode::Repeat, 1, 1, false, false);
    }
} // namespace SF::Engine
