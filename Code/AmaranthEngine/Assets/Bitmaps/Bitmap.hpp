#pragma once

#include <algorithm>
#include <cstddef>
#include <memory>
#include <string>
#include <utility>

#include <Assets/AssetPipeline.hpp>
#include <LowLevel/FileSystem/File.hpp>
#include <LowLevel/XML/XMLNodeWriter.hpp>
#include <Math/Math.hpp>
#include <Math/TypeSerialization.hpp>
#include <Rendering/RHI/Images/Image.hpp>

namespace Amaranth
{
    class Bitmap : public AssetBase, NoCopy
    {
    private: // Reflection
        AMARANTH_RTTI(Bitmap, AssetBase)

        static bool Reflect()
        {
            Reflection::SerializeContext::Instance()
                    .Class<Bitmap>()
                    ->Version(1)
                    ->Field("size", &Bitmap::size)
                    ->Field("format", &Bitmap::format)
                    ->Field("imageType", &Bitmap::imageType)
                    ->Field("srgb", &Bitmap::srgb)
                    ->Field("generateMips", &Bitmap::generateMips);
            return true;
        }

    public:
        Bitmap() = default;
        explicit Bitmap(File &filename);
        explicit Bitmap(const Ui32Vec3 &size, RHI::ImageFormat format = RHI::ImageFormat::RGBA8Srgb);
        Bitmap(std::unique_ptr<uint8_t[]> &&data, const Ui32Vec3 &size,
               RHI::ImageFormat format = RHI::ImageFormat::RGBA8Srgb);

        // Legacy 8-bit constructors: bytesPerPixel 1/2/3/4 -> R8/RG8/RGB8/RGBA8.
        Bitmap(const Ui32Vec3 &size, uint32_t bytesPerPixel);
        Bitmap(std::unique_ptr<uint8_t[]> &&data, const Ui32Vec3 &size, uint32_t bytesPerPixel);

        ~Bitmap() override = default;

        // User-declared destructor suppresses implicit moves, so declare them explicitly.
        Bitmap(Bitmap &&) noexcept            = default;
        Bitmap &operator=(Bitmap &&) noexcept = default;

        // Registry hit (custom format such as SVG) -> custom loader, otherwise OpenImageIO.
        // Pixel data is decoded to R/RG/RGBA (RGB is expanded, there is no 3-channel RHI format) at the file's
        // native depth: 8-bit -> UNorm/sRGB, 16-bit -> UNorm, half -> Float16, anything else -> Float32.
        bool Load(const InputDataVariant &in) override;
        // Registry hit -> custom writer, otherwise OpenImageIO (format picked from the file extension).
        // Throws std::runtime_error on failure.
        void Write(const File &filename) const;

        void Save() override;

        // Returns a copy converted to another pixel format (same size).
        // Integer formats are normalized to [0,1] and clamped when written; float formats are not clamped.
        // R expands to gray (R,R,R), RG expands to (R,G,0), missing alpha becomes 1,
        // and RGB(A) -> R uses Rec.709 luma. Converting to the same format makes a plain copy.
        [[nodiscard]] Bitmap Converted(RHI::ImageFormat target) const;

        explicit operator bool() const noexcept { return data != nullptr; }

        [[nodiscard]] size_t GetLength() const;

        [[nodiscard]] const File &GetFilename() const { return filename; }
        void SetFilename(const File &filename) { this->filename = filename; }

        [[nodiscard]] const std::unique_ptr<uint8_t[]> &GetData() const { return data; }
        std::unique_ptr<uint8_t[]> &GetData() { return data; }
        void SetData(std::unique_ptr<uint8_t[]> &&data) { this->data = std::move(data); }

        // Typed views of the pixel buffer (caller must pass a T matching the format's channel type).
        template<typename T>
        [[nodiscard]] const T *GetDataAs() const
        {
            return reinterpret_cast<const T *>(data.get());
        }
        template<typename T>
        [[nodiscard]] T *GetDataAs()
        {
            return reinterpret_cast<T *>(data.get());
        }

        [[nodiscard]] const Ui32Vec3 &GetSize() const { return size; }
        void SetSize(const Ui32Vec3 &size) { this->size = size; }

        [[nodiscard]] RHI::ImageFormat GetFormat() const { return format; }
        // Relabels the existing buffer; it does NOT convert pixel data. Use Converted() for that.
        void SetFormat(RHI::ImageFormat format) { this->format = format; }

        [[nodiscard]] RHI::PixelType GetPixelType() const { return RHI::ImageFormatType(format); }
        [[nodiscard]] uint32_t GetChannelCount() const { return RHI::ImageFormatChannels(format); }
        [[nodiscard]] bool IsFloat() const { return IsFloatFormat(format); }

        [[nodiscard]] uint32_t GetBytesPerPixel() const { return RHI::FormatBytesPerPixel(format); }
        // Legacy: sets an 8-bit format with the given channel count (1..4). Throws for anything else.
        void SetBytesPerPixel(uint32_t bytesPerPixel);

    private:
        bool LoadWithOIIO(const File &file, std::span<const uint8_t> memory = {});
        void WriteWithOIIO(const File &file) const;

        static size_t CalculateLength(const Ui32Vec3 &size, RHI::ImageFormat format);

        File filename;
        std::unique_ptr<uint8_t[]> data;

    public:
        Ui32Vec3 size{};
        RHI::ImageFormat format  = RHI::ImageFormat::RGBA8Srgb;
        RHI::ImageType imageType = RHI::ImageType::Image2D;

        // Import settings (only used for assets imported from a source file; Image2d only).
        bool srgb         = true; // color textures: true. Normal / roughness / data maps: false.
        bool generateMips = true;

        std::shared_ptr<Image> texture;

        void SerializeImportSettings(XMLNode &node) const override
        {
            node.SetAttribute("srgb", srgb);
            node.SetAttribute("generateMips", generateMips);
            node.SetAttribute("anisotropic", texture->description.anisotropic);
            SerializeVec(node, "Size", size);
        }

        void DeserializeImportSettings(const XMLNode &node) override
        {
            node.GetAttribute("srgb", srgb);
            node.GetAttribute("generateMips", generateMips);
            node.GetAttribute("anisotropic", texture->description.anisotropic);
            DeserializeVec(node, "size", size);
        }

        bool EnsureLoaded() override;

        void Serialize(XMLNode &node) const override
        {
            AssetBase::Serialize(node);
            node.SetAttribute("anisotropic", texture->description.anisotropic);
            node.SetAttribute("mipmaps", texture->description.mipLevels);
            node.SetAttribute("voxelSize", static_cast<int>(texture->description.voxelSize));
            XmlNodeWriter writer(node);
            ::Amaranth::Reflection::SerializeContext::Instance().Save(*this, writer);
        }

        void Deserialize(const XMLNode &node) override
        {
            AssetBase::Deserialize(node);
            node.GetAttribute("anisotropic", texture->description.anisotropic);
            node.GetAttribute("mipmaps", texture->description.mipLevels);
            node.GetAttribute("voxelSize", texture->description.voxelSize);
            XmlNodeReader reader(node);
            Reflection::SerializeContext::Instance().Load(*this, reader);
        }
    };
} // namespace Amaranth
