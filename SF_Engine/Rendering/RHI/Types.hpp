#pragma once
#include <cstdint>
#include <type_traits>
#include "Handle.hpp"

namespace SF::RHI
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

    enum class ImageFormat : uint16_t
    {
        Undefined,
        R8Unorm,
        RG8Unorm,
        RGBA8Unorm,
        RGBA8Srgb,
        BGRA8Unorm,
        BGRA8Srgb,
        R16Float,
        RG16Float,
        RGBA16Float,
        R32Float,
        RG32Float,
        RGBA32Float,
        R32Uint,
        RGB10A2Unorm,
        RG11B10Float,
        D16Unorm,
        D32Float,
        D24UnormS8Uint,
        D32FloatS8Uint,
        BC1Unorm,
        BC3Unorm,
        BC4Unorm,
        BC5Unorm,
        BC6HUfloat,
        BC7Unorm,
        Count
    }; // SF::Reflection::enum_count_v<Enum>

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

    struct Extent3D
    {
        uint32_t x = 1, y = 1, z = 1;
    }; // swap for your UVec3

    struct ImageDesc
    {
        Extent3D extent{};
        ImageType type        = ImageType::Image2D;
        ImageFormat format    = ImageFormat::Undefined;
        ImageUsageFlags usage = ImageUsageFlags::Sampled;
        MemoryUsage memory    = MemoryUsage::DeviceLocal;
        uint32_t samples      = 1;
        uint32_t mipLevels    = 1;
        uint32_t arrayLayers  = 1;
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
    };

    struct ImageViewDesc
    {
        RhiImage image;
        ImageFormat format = ImageFormat::Undefined; // Undefined = inherit
        uint32_t baseMip = 0, mipCount = ~0u, baseLayer = 0, layerCount = ~0u;
    };

} // namespace SF::RHI
