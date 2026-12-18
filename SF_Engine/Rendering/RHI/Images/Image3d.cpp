#include "Image.hpp"

namespace SF::Engine
{
    namespace
    {
        constexpr RHI::ImageUsageFlags kTransfer =
                RHI::ImageUsageFlags::TransferDst | RHI::ImageUsageFlags::TransferSrc;

        RHI::ImageDesc Prepare3D(RHI::ImageDesc d)
        {
            d.type        = RHI::ImageType::Image3D;
            d.arrayLayers = 1;
            d.usage       = d.usage | kTransfer;
            if (d.voxelSize == 0 && d.format != RHI::ImageFormat::Undefined && !RHI::IsCompressedFormat(d.format))
                d.voxelSize = RHI::FormatBytesPerPixel(d.format);
            return d;
        }

        RHI::ImageDesc Make3D(const Ui32Vec3 &extent, RHI::ImageFormat format, RHI::ImageUsageFlags usage,
                              uint32_t samples, bool anisotropic, bool mipmap, uint32_t voxelSize)
        {
            RHI::ImageDesc d;
            d.extent      = extent;
            d.format      = format;
            d.usage       = usage;
            d.samples     = samples;
            d.mipLevels   = mipmap ? Image::GetMipLevels(extent) : 1;
            d.anisotropic = anisotropic;
            d.voxelSize   = voxelSize;
            return d;
        }
    } // namespace

    Image3d::Image3d(const RHI::ImageDesc &desc, RHI::ImageFilter filter, RHI::SamplerAddressMode addressMode,
                     RHI::ImageLayout layout) : Image(Prepare3D(desc), filter, addressMode, layout)
    {
    }

    Image3d::Image3d(const Ui32Vec3 &extent, RHI::ImageFormat format, RHI::ImageLayout layout,
                     RHI::ImageUsageFlags usage, RHI::ImageFilter filter, RHI::SamplerAddressMode addressMode,
                     uint32_t samples, bool anisotropic, bool mipmap) :
        Image3d(Make3D(extent, format, usage, samples, anisotropic, mipmap, 0), filter, addressMode, layout)
    {
    }

    Image3d::Image3d(const Ui32Vec3 &extent, const uint8_t *voxels, size_t voxelSizeBytes, RHI::ImageFormat format,
                     RHI::ImageLayout layout, RHI::ImageUsageFlags usage, RHI::ImageFilter filter,
                     RHI::SamplerAddressMode addressMode, uint32_t samples, bool anisotropic, bool mipmap) :
        Image3d(Make3D(extent, format, usage, samples, anisotropic, mipmap, static_cast<uint32_t>(voxelSizeBytes)),
                filter, addressMode, layout)
    {
        Upload(voxels, voxelSizeBytes);
    }

    void Image3d::Upload(const uint8_t *voxels, size_t voxelSize) const
    {
        const Ui32Vec3 &size    = description.extent;
        const size_t totalBytes = static_cast<size_t>(size.x) * size.y * size.z * voxelSize;
        // A 3D image is one "layer" whose depth is extent.z.
        UploadLayers(std::span(reinterpret_cast<const std::byte *>(voxels), totalBytes), 1, 0);
    }

    void Image3d::SetPixels3D(const uint8_t *voxels, size_t voxelSizeBytes) const { Upload(voxels, voxelSizeBytes); }

} // namespace SF::Engine
