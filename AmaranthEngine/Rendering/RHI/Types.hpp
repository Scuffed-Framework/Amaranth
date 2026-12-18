#pragma once
#include <Math/Math.hpp>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include "Handle.hpp"

#ifdef Always
    #undef Always
#endif

namespace Amaranth::RHI
{
    template<typename E>
    struct EnableFlags : std::false_type
    {
    };
    template<typename E>
    concept FlagEnum = std::is_enum_v<E> && EnableFlags<E>::value;

    template<FlagEnum E>
    constexpr E operator|(E a, E b)
    {
        using U = std::underlying_type_t<E>;
        return E(U(a) | U(b));
    }
    template<FlagEnum E>
    constexpr E operator&(E a, E b)
    {
        using U = std::underlying_type_t<E>;
        return E(U(a) & U(b));
    }
    template<FlagEnum E>
    constexpr E &operator|=(E &a, E b)
    {
        return a = a | b;
    }
    template<FlagEnum E>
    constexpr bool HasFlag(E v, E f)
    {
        return (v & f) == f;
    }

    enum class Backend : uint8_t
    {
        Vulkan,
        D3D12
    };

    // ------------------------------------------------------------------------------------------------ pixel formats
    enum class PixelType : uint8_t
    {
        UInt8   = 0, // normalized [0,1]
        UInt16  = 1, // normalized [0,1]
        Float16 = 2, // IEEE half, unbounded
        Float32 = 3, // IEEE single, unbounded
        Int8    = 4,
        Int16   = 5
    };

    enum class FormatKind : uint8_t
    {
        Color,
        Srgb,
        Uint, // unsigned integer texels
        Depth,
        DepthStencil,
        Stencil,
        Compressed // block compressed (4x4 blocks)
    };

    struct FormatInfo
    {
        uint8_t channels;
        uint8_t bytesPerBlock; // per texel, or per 4x4 block for Compressed
        PixelType type;
        FormatKind kind;
    };

    // Single source of truth for formats. Append only. Serialization uses names (ToString / ImageFormatFromString),
    // never the numeric value, so reordering is safe for assets but keep it stable for binary caches.
    //   X(Name, channels, bytesPerBlock, PixelType, FormatKind)
#define AMARANTH_RHI_IMAGE_FORMATS(X)                                                                                  \
    X(R8Unorm, 1, 1, UInt8, Color)                                                                                     \
    X(RG8Unorm, 2, 2, UInt8, Color)                                                                                    \
    X(RGBA8Unorm, 4, 4, UInt8, Color)                                                                                  \
    X(RGBA8Srgb, 4, 4, UInt8, Srgb)                                                                                    \
    X(BGRA8Unorm, 4, 4, UInt8, Color)                                                                                  \
    X(BGRA8Srgb, 4, 4, UInt8, Srgb)                                                                                    \
    X(R16Float, 1, 2, Float16, Color)                                                                                  \
    X(RG16Float, 2, 4, Float16, Color)                                                                                 \
    X(RGBA16Float, 4, 8, Float16, Color)                                                                               \
    X(R32Float, 1, 4, Float32, Color)                                                                                  \
    X(RG32Float, 2, 8, Float32, Color)                                                                                 \
    X(RGBA32Float, 4, 16, Float32, Color)                                                                              \
    X(R32Uint, 1, 4, Float32, Uint)                                                                                    \
    X(RGB10A2Unorm, 4, 4, UInt8, Color)                                                                                \
    X(RG11B10Float, 3, 4, Float16, Color)                                                                              \
    X(D16Unorm, 1, 2, UInt16, Depth)                                                                                   \
    X(D32Float, 1, 4, Float32, Depth)                                                                                  \
    X(D24UnormS8Uint, 2, 4, UInt8, DepthStencil)                                                                       \
    X(D32FloatS8Uint, 2, 8, Float32, DepthStencil)                                                                     \
    X(BC1Unorm, 4, 8, UInt8, Compressed)                                                                               \
    X(BC3Unorm, 4, 16, UInt8, Compressed)                                                                              \
    X(BC4Unorm, 1, 8, UInt8, Compressed)                                                                               \
    X(BC5Unorm, 2, 16, UInt8, Compressed)                                                                              \
    X(BC6HUfloat, 3, 16, Float16, Compressed)                                                                          \
    X(BC7Unorm, 4, 16, UInt8, Compressed)                                                                              \
    X(S8Unorm, 1, 1, UInt8, Stencil)                                                                                   \
    X(R16Unorm, 1, 2, UInt16, Color)                                                                                   \
    X(RG16Unorm, 2, 4, UInt16, Color)                                                                                  \
    X(RGBA16Unorm, 4, 8, UInt16, Color)                                                                                \
    X(R8Uint, 1, 1, UInt8, Uint)                                                                                       \
    X(R16Uint, 1, 2, UInt16, Uint)                                                                                     \
    X(RG32Uint, 2, 8, Float32, Uint)                                                                                   \
    X(RGBA32Uint, 4, 16, Float32, Uint)                                                                                \
    X(R8Snorm, 1, 1, Int8, Color)                                                                                      \
    X(RG8Snorm, 2, 2, Int8, Color)                                                                                     \
    X(RGBA8Snorm, 4, 4, Int8, Color)                                                                                   \
    X(R16Snorm, 1, 2, Int16, Color)                                                                                    \
    X(RG16Snorm, 2, 4, Int16, Color)                                                                                   \
    X(RGBA16Snorm, 4, 8, Int16, Color)

    enum class ImageFormat : uint16_t
    {
        Undefined,
#define AMARANTH_RHI_FORMAT_ENUM(name, ch, bytes, ptype, kind) name,
        AMARANTH_RHI_IMAGE_FORMATS(AMARANTH_RHI_FORMAT_ENUM)
#undef AMARANTH_RHI_FORMAT_ENUM
        Count // Amaranth::Reflection::enum_count_v<Enum>
    };

    inline constexpr uint32_t kImageFormatCount = static_cast<uint32_t>(ImageFormat::Count);

    inline constexpr FormatInfo kFormatInfos[] = {{0, 0, PixelType::UInt8, FormatKind::Color}, // Undefined
#define AMARANTH_RHI_FORMAT_INFO(name, ch, bytes, ptype, kind) {ch, bytes, PixelType::ptype, FormatKind::kind},
                                                  AMARANTH_RHI_IMAGE_FORMATS(AMARANTH_RHI_FORMAT_INFO)
#undef AMARANTH_RHI_FORMAT_INFO
    };
    static_assert(std::size(kFormatInfos) == kImageFormatCount, "format table and enum are out of sync");

    constexpr const FormatInfo &FormatInfoOf(ImageFormat f) noexcept
    {
        const auto i = static_cast<uint32_t>(f);
        return kFormatInfos[i < kImageFormatCount ? i : 0];
    }

    constexpr const char *ToString(ImageFormat f) noexcept
    {
        switch (f)
        {
#define AMARANTH_RHI_FORMAT_NAME(name, ch, bytes, ptype, kind)                                                         \
    case ImageFormat::name:                                                                                            \
        return #name;
            AMARANTH_RHI_IMAGE_FORMATS(AMARANTH_RHI_FORMAT_NAME)
#undef AMARANTH_RHI_FORMAT_NAME
            default:
                return "Undefined";
        }
    }

    /// Inverse of ToString; Undefined for unknown names. Used for serialization.
    constexpr ImageFormat ImageFormatFromString(std::string_view name) noexcept
    {
        for (uint32_t i = 1; i < kImageFormatCount; ++i)
            if (name == ToString(static_cast<ImageFormat>(i)))
                return static_cast<ImageFormat>(i);
        return ImageFormat::Undefined;
    }

    constexpr bool IsDepthFormat(ImageFormat f) noexcept
    {
        const FormatKind k = FormatInfoOf(f).kind;
        return k == FormatKind::Depth || k == FormatKind::DepthStencil;
    }
    constexpr bool HasStencilAspect(ImageFormat f) noexcept
    {
        const FormatKind k = FormatInfoOf(f).kind;
        return k == FormatKind::DepthStencil || k == FormatKind::Stencil;
    }
    constexpr bool IsCompressedFormat(ImageFormat f) noexcept { return FormatInfoOf(f).kind == FormatKind::Compressed; }
    constexpr bool IsSrgbFormat(ImageFormat f) noexcept { return FormatInfoOf(f).kind == FormatKind::Srgb; }

    /// Linear colour format for a pixel type and channel count. 3 channels maps to 4 (3-channel textures are not
    /// universally supported). Undefined if there is none.
    constexpr ImageFormat FindImageFormat(PixelType type, uint32_t channels) noexcept
    {
        if (channels == 3)
            channels = 4;
        for (uint32_t i = 1; i < kImageFormatCount; ++i)
        {
            const FormatInfo &info = kFormatInfos[i];
            if (info.kind == FormatKind::Color && info.type == type && info.channels == channels)
                return static_cast<ImageFormat>(i);
        }
        return ImageFormat::Undefined;
    }

    constexpr PixelType ImageFormatType(ImageFormat format) noexcept { return FormatInfoOf(format).type; }
    constexpr uint32_t ImageFormatChannels(ImageFormat format) noexcept { return FormatInfoOf(format).channels; }

    constexpr uint32_t PixelTypeBytes(PixelType type) noexcept
    {
        switch (type)
        {
            case PixelType::UInt8:
                return 1;
            case PixelType::Int8:
                return 1;
            case PixelType::UInt16:
                return 2;
            case PixelType::Int16:
                return 2;
            case PixelType::Float16:
                return 2;
            case PixelType::Float32:
                return 4;
        }
        return 0;
    }

    /// Bytes per texel for uncompressed formats (per 4x4 block for block-compressed ones).
    constexpr uint32_t FormatBytesPerPixel(ImageFormat format) noexcept { return FormatInfoOf(format).bytesPerBlock; }

    constexpr bool IsFloatFormat(ImageFormat format) noexcept
    {
        const FormatInfo &i = FormatInfoOf(format);
        return i.kind != FormatKind::Uint && (i.type == PixelType::Float16 || i.type == PixelType::Float32);
    }

    // ------------------------------------------------------------------------------------------------ usage / types
    enum class ImageUsageFlags : uint32_t
    {
        None            = 0,
        Sampled         = 1 << 0,
        Storage         = 1 << 1,
        ColorAttachment = 1 << 2,
        DepthStencil    = 1 << 3,
        TransferSrc     = 1 << 4,
        TransferDst     = 1 << 5,
        InputAttachment = 1 << 6,
    };
    template<>
    struct EnableFlags<ImageUsageFlags> : std::true_type
    {
    };

    enum class ImageType : uint8_t
    {
        Image1D,
        Image2D,
        Image3D,
        Cube
    };
    enum class ImageFilter : uint8_t
    {
        Nearest,
        Linear
    };
    enum class MipmapMode : uint8_t
    {
        Nearest,
        Linear
    };
    enum class SamplerAddressMode : uint8_t
    {
        Repeat,
        MirroredRepeat,
        ClampToEdge,
        ClampToBorder
    };
    enum class BorderColor : uint8_t
    {
        TransparentBlack,
        OpaqueBlack,
        OpaqueWhite
    };
    enum class CompareOp : uint8_t
    {
        Never,
        Less,
        Equal,
        LessEqual,
        Greater,
        NotEqual,
        GreaterEqual,
        Always
    };

    // Abstract layout; backends map to VkImageLayout / D3D12_RESOURCE_STATES.
    // Prefer ResourceState + barriers on the new API; keep ImageLayout for legacy call sites.
    enum class ImageLayout : uint8_t
    {
        Undefined,
        General,
        ColorAttachment,
        DepthStencilAttachment,
        DepthStencilReadOnly,
        ShaderReadOnly,
        TransferSrc,
        TransferDst,
        Present
    };

    enum class MemoryUsage : uint8_t
    {
        DeviceLocal,
        Upload,
        Readback,
        Dynamic /*host-visible, persistently mapped*/
    };

    enum class BufferUsageFlags : uint32_t
    {
        None                  = 0,
        Vertex                = 1 << 0,
        Index                 = 1 << 1,
        Uniform               = 1 << 2,
        Storage               = 1 << 3,
        Indirect              = 1 << 4,
        TransferSrc           = 1 << 5,
        TransferDst           = 1 << 6,
        AccelerationStructure = 1 << 7,
    };
    template<>
    struct EnableFlags<BufferUsageFlags> : std::true_type
    {
    };

    struct ImageDesc
    {
        Ui32Vec3 extent{};
        ImageType type        = ImageType::Image2D;
        ImageFormat format    = ImageFormat::Undefined;
        ImageUsageFlags usage = ImageUsageFlags::Sampled;
        MemoryUsage memory    = MemoryUsage::DeviceLocal;
        uint32_t samples      = 1;
        uint32_t mipLevels    = 1;
        uint32_t arrayLayers  = 1;
        uint32_t components   = 0;
        uint32_t voxelSize    = 0;
        bool anisotropic      = true;
        const char *debugName = nullptr;
    };

    struct SamplerDesc
    {
        ImageFilter magFilter = ImageFilter::Linear, minFilter = ImageFilter::Linear;
        MipmapMode mipmap    = MipmapMode::Linear;
        SamplerAddressMode u = SamplerAddressMode::Repeat, v = u, w = u;
        float maxAnisotropy = 1.f;
        bool compareEnable  = false;
        CompareOp compareOp = CompareOp::Never;
        float minLod = 0.f, maxLod = 1000.f;
        BorderColor border = BorderColor::OpaqueWhite; // matches the engine's historical sampler default
    };

    struct ImageViewDesc
    {
        RhiImage image;
        ImageFormat format = ImageFormat::Undefined; // Undefined = inherit
        uint32_t baseMip = 0, mipCount = ~0u, baseLayer = 0, layerCount = ~0u;
        // View a Cube image as a 2D array (one slice per face). Storage writes to a cube go through this; a cube view
        // can only be sampled. Ignored for non-cube images (their array-ness already follows the image).
        bool asArray = false;
    };

} // namespace Amaranth::RHI
