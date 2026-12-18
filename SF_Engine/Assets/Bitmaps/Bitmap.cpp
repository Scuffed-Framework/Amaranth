#include "Bitmap.hpp"

#include <bit>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>

#include <Engine/Engine.hpp>
#include <Engine/Log/Log.hpp>
#include <Rendering/RHI/Images/Image.hpp>

#include <OpenImageIO/filesystem.h>
#include <OpenImageIO/imagebuf.h>
#include <OpenImageIO/imagebufalgo.h>
#include <OpenImageIO/imageio.h>
#include "Rendering/RHI/Images/ImageInternal.hpp"

namespace SF::Engine
{
    namespace
    {
        float HalfToFloat(uint16_t h)
        {
            const uint32_t sign = (h & 0x8000u) << 16;
            uint32_t exponent   = (h >> 10) & 0x1Fu;
            uint32_t mantissa   = h & 0x3FFu;
            uint32_t bits;

            if (exponent == 0)
            {
                if (mantissa == 0)
                {
                    bits = sign; // +-0
                } else
                {
                    // Subnormal half -> normal float.
                    exponent = 113;
                    while (!(mantissa & 0x400u))
                    {
                        mantissa <<= 1;
                        --exponent;
                    }
                    mantissa &= 0x3FFu;
                    bits = sign | (exponent << 23) | (mantissa << 13);
                }
            } else if (exponent == 31)
            {
                bits = sign | 0x7F800000u | (mantissa << 13); // inf / NaN
            } else
            {
                bits = sign | ((exponent + 112u) << 23) | (mantissa << 13);
            }
            return std::bit_cast<float>(bits);
        }

        uint16_t FloatToHalf(float value)
        {
            const auto x        = std::bit_cast<uint32_t>(value);
            const uint32_t sign = (x >> 16) & 0x8000u;
            const uint32_t absx = x & 0x7FFFFFFFu;

            if (absx >= 0x7F800000u) // inf / NaN
                return static_cast<uint16_t>(sign | 0x7C00u | (absx > 0x7F800000u ? 0x200u : 0u));

            if (absx >= 0x477FF000u) // >= 65520 rounds to infinity
                return static_cast<uint16_t>(sign | 0x7C00u);

            if (absx < 0x38800000u) // below the smallest normal half (2^-14)
            {
                if (absx < 0x33000000u) // below 2^-25 rounds to zero
                    return static_cast<uint16_t>(sign);

                const uint32_t exponent = absx >> 23;
                const uint32_t mantissa = (absx & 0x7FFFFFu) | 0x800000u;
                const uint32_t shift    = 126u - exponent; // 14..24
                uint32_t half           = mantissa >> shift;
                const uint32_t rem      = mantissa & ((1u << shift) - 1u);
                const uint32_t halfway  = 1u << (shift - 1u);
                if (rem > halfway || (rem == halfway && (half & 1u)))
                    ++half;
                return static_cast<uint16_t>(sign | half);
            }

            uint32_t half      = (absx - 0x38000000u) >> 13; // rebias exponent, drop 13 mantissa bits
            const uint32_t rem = absx & 0x1FFFu;
            if (rem > 0x1000u || (rem == 0x1000u && (half & 1u)))
                ++half; // a mantissa carry correctly bumps the exponent
            return static_cast<uint16_t>(sign | half);
        }

        float Saturate(float v)
        {
            return v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f; // NaN -> 0
        }

        float ReadU8(const uint8_t *p) { return static_cast<float>(*p) / 255.0f; }
        float ReadU16(const uint8_t *p)
        {
            uint16_t v;
            std::memcpy(&v, p, sizeof(v));
            return static_cast<float>(v) / 65535.0f;
        }

        float ReadS8(const uint8_t *p)
        {
            int8_t v;
            std::memcpy(&v, p, sizeof(v));
            return std::max(static_cast<float>(v) / 127.0f, -1.0f);
        }
        float ReadS16(const uint8_t *p)
        {
            int16_t v;
            std::memcpy(&v, p, sizeof(v));
            return std::max(static_cast<float>(v) / 32767.0f, -1.0f);
        }

        float ReadF16(const uint8_t *p)
        {
            uint16_t v;
            std::memcpy(&v, p, sizeof(v));
            return HalfToFloat(v);
        }
        float ReadF32(const uint8_t *p)
        {
            float v;
            std::memcpy(&v, p, sizeof(v));
            return v;
        }

        void WriteU8(uint8_t *p, float v) { *p = std::lround(Saturate(v) * 255.0f + 0.5f); }
        void WriteU16(uint8_t *p, float v)
        {
            const uint16_t out = std::lround(Saturate(v) * 65535.0f + 0.5f);
            std::memcpy(p, &out, sizeof(out));
        }

        void WriteS8(uint8_t *p, float v)
        {
            if (std::isnan(v))
                v = 0.0f; // NaN
            const auto out = static_cast<int8_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 127.0f));
            std::memcpy(p, &out, sizeof(out));
        }
        void WriteS16(uint8_t *p, float v)
        {
            if (std::isnan(v))
                v = 0.0f;
            const auto out = static_cast<int16_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f));
            std::memcpy(p, &out, sizeof(out));
        }

        void WriteF16(uint8_t *p, float v)
        {
            const uint16_t out = FloatToHalf(v);
            std::memcpy(p, &out, sizeof(out));
        }
        void WriteF32(uint8_t *p, float v) { std::memcpy(p, &v, sizeof(v)); }

        using ReadFn  = float (*)(const uint8_t *);
        using WriteFn = void (*)(uint8_t *, float);

        float (*SelectReader(RHI::PixelType type))(const unsigned char *)
        {
            switch (type)
            {
                case RHI::PixelType::UInt8:
                    return &ReadU8;
                case RHI::PixelType::UInt16:
                    return &ReadU16;
                case RHI::PixelType::Float16:
                    return &ReadF16;
                case RHI::PixelType::Float32:
                    return &ReadF32;
                case RHI::PixelType::Int8:
                    return &ReadS8;
                case RHI::PixelType::Int16:
                    return &ReadS16;
            }
            throw std::invalid_argument("Unknown pixel type");
        }

        WriteFn SelectWriter(RHI::PixelType type)
        {
            switch (type)
            {
                case RHI::PixelType::UInt8:
                    return &WriteU8;
                case RHI::PixelType::UInt16:
                    return &WriteU16;
                case RHI::PixelType::Float16:
                    return &WriteF16;
                case RHI::PixelType::Float32:
                    return &WriteF32;
                case RHI::PixelType::Int8:
                    return &WriteS8;
                case RHI::PixelType::Int16:
                    return &WriteS16;
            }
            throw std::invalid_argument("Unknown pixel type");
        }

        // ---- OpenImageIO glue ----

        OIIO::TypeDesc ToTypeDesc(RHI::PixelType type)
        {
            switch (type)
            {
                case RHI::PixelType::UInt8:
                    return OIIO::TypeDesc::UINT8;
                case RHI::PixelType::UInt16:
                    return OIIO::TypeDesc::UINT16;
                case RHI::PixelType::Float16:
                    return OIIO::TypeDesc::HALF;
                case RHI::PixelType::Float32:
                    return OIIO::TypeDesc::FLOAT;
                case RHI::PixelType::Int8:
                    return OIIO::TypeDesc::INT8;
                case RHI::PixelType::Int16:
                    return OIIO::TypeDesc::INT16;
            }
            throw std::invalid_argument("Unknown pixel type");
        }

        // Native file type -> the closest type we can hold. Anything exotic (int32, double, ...) becomes float.
        RHI::PixelType PickPixelType(OIIO::TypeDesc t)
        {
            if (t == OIIO::TypeDesc::HALF)
                return RHI::PixelType::Float16;
            if (t == OIIO::TypeDesc::UINT8)
                return RHI::PixelType::UInt8;
            if (t == OIIO::TypeDesc::INT8)
                return RHI::PixelType::Int8;
            if (t == OIIO::TypeDesc::UINT16)
                return RHI::PixelType::UInt16;
            if (t == OIIO::TypeDesc::INT16)
                return RHI::PixelType::Int16;

            return RHI::PixelType::Float32;
        }

        // channels is 1, 2 or 4.
        RHI::ImageFormat MakeFormat(RHI::PixelType type, uint32_t channels, bool srgb)
        {
            using F = RHI::ImageFormat;
            switch (type)
            {
                case RHI::PixelType::UInt8:
                    if (channels == 1)
                        return F::R8Unorm;
                    if (channels == 2)
                        return F::RG8Unorm;
                    return srgb ? F::RGBA8Srgb : F::RGBA8Unorm;
                case RHI::PixelType::UInt16:
                    return channels == 1 ? F::R16Unorm : channels == 2 ? F::RG16Unorm : F::RGBA16Unorm;
                case RHI::PixelType::Float16:
                    return channels == 1 ? F::R16Float : channels == 2 ? F::RG16Float : F::RGBA16Float;
                case RHI::PixelType::Float32:
                    return channels == 1 ? F::R32Float : channels == 2 ? F::RG32Float : F::RGBA32Float;
                case RHI::PixelType::Int8:
                    return channels == 1 ? F::R8Snorm : channels == 2 ? F::RG8Snorm : F::RGBA8Snorm;
                case RHI::PixelType::Int16:
                    return channels == 1 ? F::R16Snorm : channels == 2 ? F::RG16Snorm : F::RGBA16Snorm;
            }
            throw std::invalid_argument("Unknown pixel type");
        }
    } // namespace

    Bitmap::Bitmap(File &filename)
    {
        const InputDataVariant var = &filename;
        Bitmap::Load(var);
    }

    Bitmap::Bitmap(const Ui32Vec3 &size, RHI::ImageFormat format) : size(size), format(format)
    {
        data = std::make_unique<uint8_t[]>(CalculateLength(size, format));
    }

    Bitmap::Bitmap(std::unique_ptr<uint8_t[]> &&data, const Ui32Vec3 &size, RHI::ImageFormat format) :
        data(std::move(data)), size(size), format(format)
    {
    }

    Bitmap::Bitmap(const Ui32Vec3 &size, uint32_t bytesPerPixel) : size(size)
    {
        SetBytesPerPixel(bytesPerPixel);
        data = std::make_unique<uint8_t[]>(CalculateLength(size, format));
    }

    Bitmap::Bitmap(std::unique_ptr<uint8_t[]> &&data, const Ui32Vec3 &size, uint32_t bytesPerPixel) :
        data(std::move(data)), size(size)
    {
        SetBytesPerPixel(bytesPerPixel);
    }

    bool Bitmap::Load(const InputDataVariant &in)
    {
        if (const auto *bytes = std::get_if<std::span<const uint8_t>>(&in))
            return LoadWithOIIO(File{}, *bytes);

        const auto source = ResolveInputDataVariantSource(in);
        const File file(source->path);
        if (!LoadWithOIIO(file))
            return false;

        filename = file;
        return true;
    }

    void Bitmap::Write(const File &file) const
    {
        if (!data)
            throw std::runtime_error("Cannot write an empty bitmap: " + file.GetFullPath());

        OIIO::ImageSpec spec(static_cast<int>(size.x), static_cast<int>(size.y), static_cast<int>(GetChannelCount()),
                             ToTypeDesc(GetPixelType()));
        spec.depth = spec.full_depth = static_cast<int>(std::max(1u, size.z));
        if (format == RHI::ImageFormat::RGBA8Srgb)
            spec.attribute("oiio:ColorSpace", "sRGB");

        const OIIO::ImageBuf buf(spec,
                                 OIIO::cspan<std::byte>(reinterpret_cast<const std::byte *>(data.get()), GetLength()));
        if (!buf.write(file.GetFullPath()))
            throw std::runtime_error("OIIO: failed to write '" + file.GetFullPath() + "': " + buf.geterror());
    }

    bool Bitmap::LoadWithOIIO(const File &file, std::span<const uint8_t> memory)
    {
        const std::string path = memory.empty() ? file.GetFullPath() : "memory";

        OIIO::Filesystem::IOMemReader reader(memory.data(), memory.size());
        OIIO::Filesystem::IOProxy *proxy = memory.empty() ? nullptr : &reader;

        OIIO::ImageSpec config;
        if (proxy)
            config.attribute("oiio:ioproxy", OIIO::TypeDesc::PTR, &proxy);

        // Peek at the header to learn the native type/channels, then close.
        OIIO::ImageSpec nativeSpec;
        {
            auto input = OIIO::ImageInput::open(path, &config);
            if (!input)
            {
                Log::Error("OIIO: failed to open '{}': {}", path, OIIO::geterror());
                return false;
            }
            nativeSpec = input->spec();
            input->close();
        }

        OIIO::ImageBuf buf;
        buf.reset(path, 0, 0, {}, &config, proxy);

        const RHI::PixelType pixelType = PickPixelType(nativeSpec.format);
        const OIIO::TypeDesc readType  = ToTypeDesc(pixelType);
        const int srcChannels          = nativeSpec.nchannels;
        const bool hasAlpha            = nativeSpec.alpha_channel >= 0;

        // Target layout: 1 -> R, 2 (no alpha) -> RG, everything else -> RGBA.
        const int dstChannels = srcChannels == 1 ? 1 : (srcChannels == 2 && !hasAlpha) ? 2 : 4;

        // Subimage 0, mip 0 only. force = true so the pixels are converted to readType while reading.
        if (!buf.read(0, 0, true, readType))
        {
            Log::Error("OIIO: failed to read '{}': {}", path, buf.geterror());
            return false;
        }

        if (buf.orientation() != 1)
            buf = OIIO::ImageBufAlgo::reorient(buf);

        if (dstChannels != srcChannels || srcChannels == 2 || srcChannels == 3)
        {
            std::vector<int> order(static_cast<size_t>(dstChannels), 0);
            std::vector<float> values(static_cast<size_t>(dstChannels), 0.0f);
            if (srcChannels == 1)
            {
                order = {0};
            } else if (srcChannels == 2 && !hasAlpha)
            {
                order = {0, 1};
            } else if (srcChannels == 2) // gray + alpha -> RGBA
            {
                order = {0, 0, 0, 1};
            } else if (srcChannels == 3) // RGB -> RGBA, opaque
            {
                order  = {0, 1, 2, -1};
                values = {0.0f, 0.0f, 0.0f, 1.0f};
            } else // >4 channels: keep the first four
            {
                order = {0, 1, 2, 3};
            }

            OIIO::ImageBuf shuffled = OIIO::ImageBufAlgo::channels(buf, dstChannels, order, values);
            if (shuffled.has_error())
            {
                Log::Error("OIIO: channel shuffle failed for '{}': {}", path, shuffled.geterror());
                return false;
            }
            buf = std::move(shuffled);
        }

        const OIIO::ImageSpec &spec = buf.spec();
        const uint32_t depth        = static_cast<uint32_t>(std::max(1, spec.depth));

        const Ui32Vec3 newSize(static_cast<uint32_t>(spec.width), static_cast<uint32_t>(spec.height), depth);
        const RHI::ImageFormat newFormat = MakeFormat(pixelType, static_cast<uint32_t>(dstChannels), srgb);

        auto pixels = std::make_unique<uint8_t[]>(CalculateLength(newSize, newFormat));
        if (!buf.get_pixels(buf.roi(), readType, pixels.get()))
        {
            Log::Error("OIIO: failed to copy pixels of '{}': {}", path, buf.geterror());
            return false;
        }

        data      = std::move(pixels);
        size      = newSize;
        format    = newFormat;
        imageType = depth > 1 ? RHI::ImageType::Image3D : RHI::ImageType::Image2D;
        return true;
    }


    void Bitmap::WriteWithOIIO(const File &file) const
    {
        if (!data)
            throw std::runtime_error("Cannot write an empty bitmap: " + file.GetFullPath());

        OIIO::ImageSpec spec(static_cast<int>(size.x), static_cast<int>(size.y), static_cast<int>(GetChannelCount()),
                             ToTypeDesc(GetPixelType()));
        spec.depth = spec.full_depth = static_cast<int>(std::max(1u, size.z));
        if (format == RHI::ImageFormat::RGBA8Srgb)
            spec.attribute("oiio:ColorSpace", "sRGB");

        // Non-owning view over our buffer, nothing is copied.
        const OIIO::ImageBuf buf(spec,
                                 OIIO::cspan<std::byte>(reinterpret_cast<const std::byte *>(data.get()), GetLength()));

        // Format/codec is chosen from the extension. Types the codec can't store (e.g. half -> PNG) are
        // converted by OIIO.
        if (!buf.write(file.GetFullPath()))
            throw std::runtime_error("OIIO: failed to write '" + file.GetFullPath() + "': " + buf.geterror());
    }

    void Bitmap::Save()
    {
        // Imported (source-backed) assets persist as a .meta sidecar next to the source image.
        if (!assetPath.empty())
        {
            SaveMeta();
            return;
        }

        XMLModule *writer = XMLModule::Get();
        writer->SetRootNode(RTTI_TypeName());
        XMLNode root = writer->GetRootNode();
        AssetBase::Serialize(root);

        root.SetAttribute("Filename", filename.GetFullPath());
        if (texture)
        {
            root.SetAttribute("Filter", static_cast<int>(texture->GetFilter()));
            root.SetAttribute("AddressMode", static_cast<int>(texture->GetAddressMode()));
            root.SetAttribute("Format", static_cast<int>(texture->GetFormat()));
            root.SetAttribute("Samples", static_cast<int>(texture->GetSamples()));
            root.SetAttribute("MipLevels", static_cast<int>(texture->GetMipLevels()));
            root.SetAttribute("ArrayLayers", static_cast<int>(texture->GetArrayLevels()));
            root.SetAttribute("UsageBits", static_cast<int>(texture->GetUsage()));
            root.SetAttribute("Layout", static_cast<int>(texture->GetLayout()));
            root.SetAttribute("Anisotropic", texture->IsAnisotropic());
            root.SetAttribute("ArrayItemsCount", texture->GetArrayLevels());
        }

        if (!writer->SaveToFile((GetEngineAssetsPath() / (name + ".xml")).string()))
            Log::Error("Failed to save image asset to file!");
    }

    Bitmap Bitmap::Converted(RHI::ImageFormat target) const
    {
        if (!data)
        {
            throw std::runtime_error("Cannot convert an empty bitmap");
        }

        Bitmap result(size, target);
        result.filename = filename;

        if (target == format)
        {
            std::memcpy(result.data.get(), data.get(), GetLength());
            return result;
        }

        const uint32_t srcChannels = RHI::ImageFormatChannels(format);
        const uint32_t dstChannels = RHI::ImageFormatChannels(target);
        const size_t srcBytes      = PixelTypeBytes(RHI::ImageFormatType(format));
        const size_t dstBytes      = PixelTypeBytes(RHI::ImageFormatType(target));
        const ReadFn read          = SelectReader(RHI::ImageFormatType(format));
        const WriteFn write        = SelectWriter(RHI::ImageFormatType(target));

        const size_t pixelCount = static_cast<size_t>(size.x) * static_cast<size_t>(size.y);
        const uint8_t *src      = data.get();
        uint8_t *dst            = result.data.get();

        for (size_t i = 0; i < pixelCount; ++i)
        {
            float c[4] = {0.0f, 0.0f, 0.0f, 1.0f};

            for (uint32_t ch = 0; ch < srcChannels; ++ch)
                c[ch] = read(src + (i * srcChannels + ch) * srcBytes);

            if (srcChannels == 1) // gray -> RGB
                c[1] = c[2] = c[0];

            if (dstChannels == 1 && srcChannels >= 3) // color -> gray (Rec.709 luma)
                c[0] = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];

            for (uint32_t ch = 0; ch < dstChannels; ++ch)
                write(dst + (i * dstChannels + ch) * dstBytes, c[ch]);
        }

        return result;
    }

    void Bitmap::SetBytesPerPixel(uint32_t bytesPerPixel)
    {
        switch (bytesPerPixel)
        {
            case 1:
                format = RHI::ImageFormat::R8Unorm;
                break;
            case 2:
                format = RHI::ImageFormat::RG8Unorm;
                break;
            case 3:
                // No.
                break;
            case 4:
                format = RHI::ImageFormat::RGBA8Unorm;
                break;
            default:
                throw std::invalid_argument("SetBytesPerPixel only supports 8-bit formats (1-4 bytes); "
                                            "use SetFormat() for 16-bit and float data");
        }
    }

    size_t Bitmap::GetLength() const { return CalculateLength(size, format); }

    size_t Bitmap::CalculateLength(const Ui32Vec3 &size, RHI::ImageFormat format)
    {
        return static_cast<size_t>(size.x) * static_cast<size_t>(size.y) * static_cast<size_t>(size.z) *
               RHI::FormatBytesPerPixel(format);
    }
    bool Bitmap::EnsureLoaded()
    {
        AssetBase::EnsureLoaded();

        if (texture)
            return true;

        if (assetPath.empty() || !std::filesystem::exists(assetPath))
            return false;

        const bool hdr                = this->IsFloat();
        const RHI::ImageFormat fmt    = hdr ? RHI::ImageFormat::RGBA16Float
                                            : (srgb ? RHI::ImageFormat::RGBA8Srgb : RHI::ImageFormat::RGBA8Unorm);
        const RHI::ImageFormat wanted = hdr ? RHI::ImageFormat::RGBA16Float : RHI::ImageFormat::RGBA8Srgb;
        if (this->GetFormat() != wanted)
            SetFormat(wanted); // TODO: is this illegal?

        filename = assetPath;
        switch (imageType)
        {
            using enum RHI::ImageType;
            case Image1D:
                texture = detail::MakeImage1d(*this, fmt, RHI::ImageLayout::ShaderReadOnly,
                                              RHI::ImageUsageFlags::ColorAttachment | RHI::ImageUsageFlags::Storage,
                                              RHI::ImageFilter::Linear, RHI::SamplerAddressMode::ClampToEdge, 1, size.z,
                                              true, generateMips);
                break;
            case Image2D:
                texture = detail::MakeImage1d(*this, fmt, RHI::ImageLayout::ShaderReadOnly,
                                              RHI::ImageUsageFlags::Sampled | RHI::ImageUsageFlags::TransferDst,
                                              RHI::ImageFilter::Linear, RHI::SamplerAddressMode::Repeat, 1, size.z,
                                              true, generateMips);
                break;
            case Image3D:
            {
                break;
            }
            default:
            {
                Log::Error("Invalid texture type!");
                texture.reset();
                break;
            }
        }
        return false;
    }
} // namespace SF::Engine
