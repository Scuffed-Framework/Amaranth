#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#include <Assets/Bitmaps/Bitmap.hpp>
#include <Rendering/RHI/Images/Image.hpp>

/// Bitmap -> Image glue. Image itself never includes Bitmap; the Bitmap side (EnsureLoaded / Load) calls these.
namespace SF::Engine::detail
{
    /// Texel data for `layers` layers taken from `bitmap` (size.z = its layer count, layers are contiguous).
    /// If the bitmap has fewer layers than requested, its layers repeat cyclically (a 2D bitmap fills every layer).
    inline std::vector<std::byte> GatherLayers(const Bitmap &bitmap, uint32_t layers)
    {
        const uint32_t srcLayers = std::max(1u, bitmap.GetSize().z);
        const size_t layerBytes  = bitmap.GetLength() / srcLayers;

        std::vector<std::byte> out(layerBytes * layers);
        const auto *src = reinterpret_cast<const std::byte *>(bitmap.GetData().get());
        for (uint32_t l = 0; l < layers; ++l)
            std::memcpy(out.data() + l * layerBytes, src + static_cast<size_t>(l % srcLayers) * layerBytes, layerBytes);
        return out;
    }

    /// Describes a 2D image that can hold `bitmap`. `gpuFormat` may differ from the bitmap's pixel format
    /// (e.g. Srgb vs Unorm) as long as the bytes per pixel match.
    inline RHI::ImageDesc DescribeBitmap2D(const Bitmap &bitmap, RHI::ImageFormat gpuFormat, RHI::ImageUsageFlags usage,
                                           uint32_t samples, uint32_t arrayLayers, bool anisotropic, bool mipmap)
    {
        RHI::ImageDesc d;
        d.type        = RHI::ImageType::Image2D;
        d.extent      = {bitmap.GetSize().x, bitmap.GetSize().y, 1};
        d.format      = gpuFormat;
        d.usage       = usage;
        d.samples     = samples;
        d.arrayLayers = arrayLayers ? arrayLayers : std::max(1u, bitmap.GetSize().z);
        d.mipLevels   = mipmap ? Image::GetMipLevels(d.extent) : 1;
        d.components  = bitmap.GetBytesPerPixel();
        d.anisotropic = anisotropic;
        return d;
    }

    /// Creates an Image2d from a bitmap and uploads its pixels. Returns null if the bitmap has no pixel data.
    inline std::shared_ptr<Image2d> MakeImage2d(const Bitmap &bitmap, RHI::ImageFormat gpuFormat,
                                                RHI::ImageLayout layout, RHI::ImageUsageFlags usage,
                                                RHI::ImageFilter filter, RHI::SamplerAddressMode addressMode,
                                                uint32_t samples, uint32_t arrayLayers, bool anisotropic, bool mipmap)
    {
        if (!bitmap || bitmap.GetSize().x == 0 || bitmap.GetSize().y == 0)
            return nullptr;

        auto img = std::make_shared<Image2d>(
                DescribeBitmap2D(bitmap, gpuFormat, usage, samples, arrayLayers, anisotropic, mipmap), filter,
                addressMode, layout);
        const uint32_t layers = img->GetArrayLevels();
        img->UploadAndFinalize(GatherLayers(bitmap, layers), layers, 0);
        img->GenerateTexId();
        return img;
    }

    /// Creates an Image1d (an Nx1 2D image) from a bitmap, flattened row by row and replicated into every layer.
    inline std::shared_ptr<Image1d> MakeImage1d(const Bitmap &bitmap, RHI::ImageFormat gpuFormat,
                                                RHI::ImageLayout layout, RHI::ImageUsageFlags usage,
                                                RHI::ImageFilter filter, RHI::SamplerAddressMode addressMode,
                                                uint32_t samples, uint32_t arrayLayers, bool anisotropic, bool mipmap)
    {
        if (!bitmap)
            return nullptr;

        RHI::ImageDesc d;
        d.type        = RHI::ImageType::Image2D;
        d.extent      = {bitmap.GetSize().x * bitmap.GetSize().y, 1, 1};
        d.format      = gpuFormat;
        d.usage       = usage;
        d.samples     = samples;
        d.arrayLayers = std::max(1u, arrayLayers);
        d.mipLevels   = mipmap ? Image::GetMipLevels(d.extent) : 1;
        d.components  = bitmap.GetBytesPerPixel();
        d.anisotropic = anisotropic;

        auto img                = std::make_shared<Image1d>(d, filter, addressMode, layout);
        const uint32_t layers   = img->GetArrayLevels();
        const size_t layerBytes = bitmap.GetLength();
        std::vector<std::byte> texels(layerBytes * layers);
        for (uint32_t l = 0; l < layers; ++l)
            std::memcpy(texels.data() + l * layerBytes, bitmap.GetData().get(), layerBytes);
        img->UploadAndFinalize(texels, layers, 0);
        img->GenerateTexId();
        return img;
    }
} // namespace SF::Engine::detail
