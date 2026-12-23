#pragma once
#ifndef VK_NO_PROTOTYPES
    #define VK_NO_PROTOTYPES
#endif
#include <volk.h>

#ifdef None
    #undef None // X11 macro collides with ImageUsageFlags::None etc.
#endif
#ifdef Always
    #undef Always
#endif

#include <Rendering/RHI/CommandList.hpp>
#include <Rendering/RHI/Descs.hpp>
#include <Rendering/RHI/Result.hpp>
#include <Rendering/RHI/Types.hpp>

// Pure RHI <-> Vulkan enum conversions. No state, no device access. Shared by the device, command lists,
// swapchain and by the engine-side Image/Buffer interop (Vk* -> RHI at the serialization boundary).

namespace Amaranth::RHI::Vulkan
{
    // ---------------------------------------------------------------- formats
    // One entry per RHI format (Undefined excluded). The static_assert below fails the build if a format is added
    // to AMARANTH_RHI_IMAGE_FORMATS without a Vulkan mapping.
    //   X(RHI name, VkFormat)
#define AMARANTH_VK_FORMAT_MAP(X)                                                                                      \
    X(R8Unorm, VK_FORMAT_R8_UNORM)                                                                                     \
    X(RG8Unorm, VK_FORMAT_R8G8_UNORM)                                                                                  \
    X(RGBA8Unorm, VK_FORMAT_R8G8B8A8_UNORM)                                                                            \
    X(RGBA8Srgb, VK_FORMAT_R8G8B8A8_SRGB)                                                                              \
    X(BGRA8Unorm, VK_FORMAT_B8G8R8A8_UNORM)                                                                            \
    X(BGRA8Srgb, VK_FORMAT_B8G8R8A8_SRGB)                                                                              \
    X(R16Float, VK_FORMAT_R16_SFLOAT)                                                                                  \
    X(RG16Float, VK_FORMAT_R16G16_SFLOAT)                                                                              \
    X(RGBA16Float, VK_FORMAT_R16G16B16A16_SFLOAT)                                                                      \
    X(R32Float, VK_FORMAT_R32_SFLOAT)                                                                                  \
    X(RG32Float, VK_FORMAT_R32G32_SFLOAT)                                                                              \
    X(RGBA32Float, VK_FORMAT_R32G32B32A32_SFLOAT)                                                                      \
    X(R32Uint, VK_FORMAT_R32_UINT)                                                                                     \
    X(RGB10A2Unorm, VK_FORMAT_A2B10G10R10_UNORM_PACK32)                                                                \
    X(RG11B10Float, VK_FORMAT_B10G11R11_UFLOAT_PACK32)                                                                 \
    X(D16Unorm, VK_FORMAT_D16_UNORM)                                                                                   \
    X(D32Float, VK_FORMAT_D32_SFLOAT)                                                                                  \
    X(D24UnormS8Uint, VK_FORMAT_D24_UNORM_S8_UINT)                                                                     \
    X(D32FloatS8Uint, VK_FORMAT_D32_SFLOAT_S8_UINT)                                                                    \
    X(BC1Unorm, VK_FORMAT_BC1_RGBA_UNORM_BLOCK)                                                                        \
    X(BC3Unorm, VK_FORMAT_BC3_UNORM_BLOCK)                                                                             \
    X(BC4Unorm, VK_FORMAT_BC4_UNORM_BLOCK)                                                                             \
    X(BC5Unorm, VK_FORMAT_BC5_UNORM_BLOCK)                                                                             \
    X(BC6HUfloat, VK_FORMAT_BC6H_UFLOAT_BLOCK)                                                                         \
    X(BC7Unorm, VK_FORMAT_BC7_UNORM_BLOCK)                                                                             \
    X(S8Unorm, VK_FORMAT_S8_UINT)                                                                                      \
    X(R16Unorm, VK_FORMAT_R16_UNORM)                                                                                   \
    X(RG16Unorm, VK_FORMAT_R16G16_UNORM)                                                                               \
    X(RGBA16Unorm, VK_FORMAT_R16G16B16A16_UNORM)                                                                       \
    X(R8Uint, VK_FORMAT_R8_UINT)                                                                                       \
    X(R16Uint, VK_FORMAT_R16_UINT)                                                                                     \
    X(RG32Uint, VK_FORMAT_R32G32_UINT)                                                                                 \
    X(RGBA32Uint, VK_FORMAT_R32G32B32A32_UINT)                                                                         \
    X(R8Snorm, VK_FORMAT_R8_SNORM)                                                                                     \
    X(RG8Snorm, VK_FORMAT_R8G8_SNORM)                                                                                  \
    X(RGBA8Snorm, VK_FORMAT_R8G8B8A8_SNORM)                                                                            \
    X(R16Snorm, VK_FORMAT_R16_SNORM)                                                                                   \
    X(RG16Snorm, VK_FORMAT_R16G16_SNORM)                                                                               \
    X(RGBA16Snorm, VK_FORMAT_R16G16B16A16_SNORM)

    namespace detail
    {
        constexpr uint32_t CountVkFormatMap()
        {
            uint32_t n = 0;
#define AMARANTH_VK_COUNT(name, vk) ++n;
            AMARANTH_VK_FORMAT_MAP(AMARANTH_VK_COUNT)
#undef AMARANTH_VK_COUNT
            return n;
        }
        static_assert(CountVkFormatMap() == kImageFormatCount - 1, "every RHI ImageFormat needs a VkFormat mapping");
    } // namespace detail

    [[nodiscard]] constexpr VkFormat ToVk(ImageFormat f) noexcept
    {
        switch (f)
        {
#define AMARANTH_VK_TO(name, vk)                                                                                       \
    case ImageFormat::name:                                                                                            \
        return vk;
            AMARANTH_VK_FORMAT_MAP(AMARANTH_VK_TO)
#undef AMARANTH_VK_TO
            default:
                return VK_FORMAT_UNDEFINED;
        }
    }

    /// Unknown formats map to Undefined; callers at serialization boundaries must check and log.
    [[nodiscard]] constexpr ImageFormat FromVk(VkFormat f) noexcept
    {
        switch (f)
        {
#define AMARANTH_VK_FROM(name, vk)                                                                                     \
    case vk:                                                                                                           \
        return ImageFormat::name;
            AMARANTH_VK_FORMAT_MAP(AMARANTH_VK_FROM)
#undef AMARANTH_VK_FROM
            default:
                return ImageFormat::Undefined;
        }
    }

    [[nodiscard]] constexpr bool IsDepth(ImageFormat f) noexcept { return IsDepthFormat(f); }
    [[nodiscard]] constexpr bool HasStencil(ImageFormat f) noexcept { return HasStencilAspect(f); }
    [[nodiscard]] constexpr bool IsCompressed(ImageFormat f) noexcept { return IsCompressedFormat(f); }

    /// Default view aspect: depth-stencil formats use depth only (sampled views must be single-aspect).
    [[nodiscard]] constexpr VkImageAspectFlags AspectOf(ImageFormat f) noexcept
    {
        if (FormatInfoOf(f).kind == FormatKind::Stencil)
            return VK_IMAGE_ASPECT_STENCIL_BIT;
        return IsDepth(f) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    }
    [[nodiscard]] constexpr VkImageAspectFlags FullAspectOf(ImageFormat f) noexcept
    {
        if (FormatInfoOf(f).kind == FormatKind::Stencil)
            return VK_IMAGE_ASPECT_STENCIL_BIT;
        if (!IsDepth(f))
            return VK_IMAGE_ASPECT_COLOR_BIT;
        return HasStencil(f) ? (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT) : VK_IMAGE_ASPECT_DEPTH_BIT;
    }

    // ---------------------------------------------------------------- usage
    [[nodiscard]] constexpr VkImageUsageFlags ToVk(ImageUsageFlags u) noexcept
    {
        VkImageUsageFlags r = 0;
        if (HasFlag(u, ImageUsageFlags::Sampled))
            r |= VK_IMAGE_USAGE_SAMPLED_BIT;
        if (HasFlag(u, ImageUsageFlags::Storage))
            r |= VK_IMAGE_USAGE_STORAGE_BIT;
        if (HasFlag(u, ImageUsageFlags::ColorAttachment))
            r |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        if (HasFlag(u, ImageUsageFlags::DepthStencil))
            r |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        if (HasFlag(u, ImageUsageFlags::TransferSrc))
            r |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        if (HasFlag(u, ImageUsageFlags::TransferDst))
            r |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (HasFlag(u, ImageUsageFlags::InputAttachment))
            r |= VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
        return r;
    }
    [[nodiscard]] constexpr ImageUsageFlags FromVkImageUsage(VkImageUsageFlags u) noexcept
    {
        ImageUsageFlags r = ImageUsageFlags::None;
        if (u & VK_IMAGE_USAGE_SAMPLED_BIT)
            r |= ImageUsageFlags::Sampled;
        if (u & VK_IMAGE_USAGE_STORAGE_BIT)
            r |= ImageUsageFlags::Storage;
        if (u & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)
            r |= ImageUsageFlags::ColorAttachment;
        if (u & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)
            r |= ImageUsageFlags::DepthStencil;
        if (u & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
            r |= ImageUsageFlags::TransferSrc;
        if (u & VK_IMAGE_USAGE_TRANSFER_DST_BIT)
            r |= ImageUsageFlags::TransferDst;
        if (u & VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT)
            r |= ImageUsageFlags::InputAttachment;
        return r;
    }

    [[nodiscard]] constexpr VkBufferUsageFlags ToVk(BufferUsageFlags u) noexcept
    {
        VkBufferUsageFlags r = 0;
        if (HasFlag(u, BufferUsageFlags::Vertex))
            r |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
        if (HasFlag(u, BufferUsageFlags::Index))
            r |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
        if (HasFlag(u, BufferUsageFlags::Uniform))
            r |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
        if (HasFlag(u, BufferUsageFlags::Storage))
            r |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        if (HasFlag(u, BufferUsageFlags::Indirect))
            r |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
        if (HasFlag(u, BufferUsageFlags::TransferSrc))
            r |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        if (HasFlag(u, BufferUsageFlags::TransferDst))
            r |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if (HasFlag(u, BufferUsageFlags::AccelerationStructure))
            r |= VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                 VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
        return r;
    }
    [[nodiscard]] constexpr BufferUsageFlags FromVkBufferUsage(VkBufferUsageFlags u) noexcept
    {
        BufferUsageFlags r = BufferUsageFlags::None;
        if (u & VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)
            r |= BufferUsageFlags::Vertex;
        if (u & VK_BUFFER_USAGE_INDEX_BUFFER_BIT)
            r |= BufferUsageFlags::Index;
        if (u & VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)
            r |= BufferUsageFlags::Uniform;
        if (u & VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)
            r |= BufferUsageFlags::Storage;
        if (u & VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT)
            r |= BufferUsageFlags::Indirect;
        if (u & VK_BUFFER_USAGE_TRANSFER_SRC_BIT)
            r |= BufferUsageFlags::TransferSrc;
        if (u & VK_BUFFER_USAGE_TRANSFER_DST_BIT)
            r |= BufferUsageFlags::TransferDst;
        return r;
    }

    // ---------------------------------------------------------------- sampler / compare
    [[nodiscard]] constexpr VkFilter ToVk(ImageFilter f) noexcept
    {
        return f == ImageFilter::Nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    }
    [[nodiscard]] constexpr ImageFilter FromVk(VkFilter f) noexcept
    {
        return f == VK_FILTER_NEAREST ? ImageFilter::Nearest : ImageFilter::Linear;
    }
    [[nodiscard]] constexpr VkSamplerMipmapMode ToVk(MipmapMode m) noexcept
    {
        return m == MipmapMode::Nearest ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
    }
    [[nodiscard]] constexpr VkSamplerAddressMode ToVk(SamplerAddressMode m) noexcept
    {
        switch (m)
        {
            case SamplerAddressMode::Repeat:
                return VK_SAMPLER_ADDRESS_MODE_REPEAT;
            case SamplerAddressMode::MirroredRepeat:
                return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
            case SamplerAddressMode::ClampToEdge:
                return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            case SamplerAddressMode::ClampToBorder:
                return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        }
        return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    }
    [[nodiscard]] constexpr SamplerAddressMode FromVk(VkSamplerAddressMode m) noexcept
    {
        switch (m)
        {
            case VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT:
                return SamplerAddressMode::MirroredRepeat;
            case VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE:
                return SamplerAddressMode::ClampToEdge;
            case VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER:
                return SamplerAddressMode::ClampToBorder;
            default:
                return SamplerAddressMode::Repeat;
        }
    }
    [[nodiscard]] constexpr VkBorderColor ToVk(BorderColor c) noexcept
    {
        switch (c)
        {
            case BorderColor::TransparentBlack:
                return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
            case BorderColor::OpaqueBlack:
                return VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
            case BorderColor::OpaqueWhite:
                return VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        }
        return VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    }
    [[nodiscard]] constexpr VkCompareOp ToVk(CompareOp c) noexcept
    {
        switch (c)
        {
            case CompareOp::Never:
                return VK_COMPARE_OP_NEVER;
            case CompareOp::Less:
                return VK_COMPARE_OP_LESS;
            case CompareOp::Equal:
                return VK_COMPARE_OP_EQUAL;
            case CompareOp::LessEqual:
                return VK_COMPARE_OP_LESS_OR_EQUAL;
            case CompareOp::Greater:
                return VK_COMPARE_OP_GREATER;
            case CompareOp::NotEqual:
                return VK_COMPARE_OP_NOT_EQUAL;
            case CompareOp::GreaterEqual:
                return VK_COMPARE_OP_GREATER_OR_EQUAL;
            case CompareOp::Always:
                return VK_COMPARE_OP_ALWAYS;
        }
        return VK_COMPARE_OP_ALWAYS;
    }

    /// RHI stores MSAA as a plain count; Vulkan's flag bits are the same numbers. Caller validates power of two.
    [[nodiscard]] constexpr VkSampleCountFlagBits ToVkSamples(uint32_t count) noexcept
    {
        return static_cast<VkSampleCountFlagBits>(count);
    }
    [[nodiscard]] constexpr uint32_t FromVk(VkSampleCountFlagBits s) noexcept { return static_cast<uint32_t>(s); }

    // ---------------------------------------------------------------- layouts
    [[nodiscard]] constexpr VkImageLayout ToVk(ImageLayout l) noexcept
    {
        switch (l)
        {
            case ImageLayout::Undefined:
                return VK_IMAGE_LAYOUT_UNDEFINED;
            case ImageLayout::General:
                return VK_IMAGE_LAYOUT_GENERAL;
            case ImageLayout::ColorAttachment:
                return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            case ImageLayout::DepthStencilAttachment:
                return VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            case ImageLayout::DepthStencilReadOnly:
                return VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
            case ImageLayout::ShaderReadOnly:
                return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            case ImageLayout::TransferSrc:
                return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            case ImageLayout::TransferDst:
                return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            case ImageLayout::Present:
                return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        }
        return VK_IMAGE_LAYOUT_UNDEFINED;
    }
    [[nodiscard]] constexpr ImageLayout FromVk(VkImageLayout l) noexcept
    {
        switch (l)
        {
            case VK_IMAGE_LAYOUT_GENERAL:
                return ImageLayout::General;
            case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
                return ImageLayout::ColorAttachment;
            case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
                return ImageLayout::DepthStencilAttachment;
            case VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:
                return ImageLayout::DepthStencilReadOnly;
            case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
                return ImageLayout::ShaderReadOnly;
            case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
                return ImageLayout::TransferSrc;
            case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
                return ImageLayout::TransferDst;
            case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR:
                return ImageLayout::Present;
            default:
                return ImageLayout::Undefined;
        }
    }

    // ---------------------------------------------------------------- ResourceState -> sync2
    struct StateInfo
    {
        VkPipelineStageFlags2 stages = 0;
        VkAccessFlags2 access        = 0;
        VkImageLayout layout         = VK_IMAGE_LAYOUT_UNDEFINED;
    };

    constexpr VkPipelineStageFlags2 kAllShaderStages =
            VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_TESSELLATION_CONTROL_SHADER_BIT |
            VK_PIPELINE_STAGE_2_TESSELLATION_EVALUATION_SHADER_BIT | VK_PIPELINE_STAGE_2_GEOMETRY_SHADER_BIT |
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

    /// Image layout is taken from the last matching state bit; combining incompatible layouts
    /// (e.g. RenderTarget|CopySource) in one state is invalid and should be asserted by validation.
    [[nodiscard]] inline StateInfo ToVk(ResourceState s, bool isImage) noexcept
    {
        StateInfo r;
        auto add = [&](ResourceState bit, VkPipelineStageFlags2 st, VkAccessFlags2 ac, VkImageLayout lay)
        {
            if (!HasFlag(s, bit))
                return;
            r.stages |= st;
            r.access |= ac;
            if (isImage && lay != VK_IMAGE_LAYOUT_UNDEFINED)
                r.layout = lay;
        };
        constexpr auto U = VK_IMAGE_LAYOUT_UNDEFINED;

        add(ResourceState::Common, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL);
        add(ResourceState::VertexBuffer, VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT,
            VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT, U);
        add(ResourceState::IndexBuffer, VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT, VK_ACCESS_2_INDEX_READ_BIT, U);
        add(ResourceState::UniformBuffer, kAllShaderStages, VK_ACCESS_2_UNIFORM_READ_BIT, U);
        add(ResourceState::IndirectArgument, VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
            VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT, U);
        add(ResourceState::ShaderResource, kAllShaderStages,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        add(ResourceState::ShaderResourcePS, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        // General-layout images are also read through samplers (the frame graph binds its own storage outputs as
        // Sampled(..., General) in SSR, clouds, atmosphere, probe, HiZ), so a barrier whose destination is
        // UnorderedAccess has to make writes visible to sampled reads too. Without SHADER_SAMPLED_READ here the
        // texture cache keeps serving the previous contents: stale history, stale LUTs, and (since the same cache
        // state alternates with the ping-pong parity) a result that flips every other frame.
        add(ResourceState::UnorderedAccess, kAllShaderStages,
            VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            VK_IMAGE_LAYOUT_GENERAL);
        add(ResourceState::RenderTarget, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        add(ResourceState::DepthWrite,
            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
        add(ResourceState::DepthRead,
            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT |
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        add(ResourceState::CopySource, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        add(ResourceState::CopyDest, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        add(ResourceState::ResolveSource, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        add(ResourceState::ResolveDest, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        add(ResourceState::Present, VK_PIPELINE_STAGE_2_NONE, 0, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        add(ResourceState::AccelerationStructureRead,
            VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | kAllShaderStages,
            VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR, U);
        add(ResourceState::AccelerationStructureWrite, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
            VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR, U);

        if (s == ResourceState::Undefined)
        {
            r.stages = VK_PIPELINE_STAGE_2_NONE;
            r.access = 0;
            r.layout = VK_IMAGE_LAYOUT_UNDEFINED;
        }
        return r;
    }

    // ---------------------------------------------------------------- results
    [[nodiscard]] constexpr Result FromVkResult(VkResult r) noexcept
    {
        switch (r)
        {
            case VK_SUCCESS:
            case VK_SUBOPTIMAL_KHR:
                return Result::Ok;
            case VK_NOT_READY:
                return Result::NotReady;
            case VK_TIMEOUT:
                return Result::Timeout;
            case VK_ERROR_OUT_OF_HOST_MEMORY:
                return Result::OutOfHostMemory;
            case VK_ERROR_OUT_OF_DEVICE_MEMORY:
                return Result::OutOfDeviceMemory;
            case VK_ERROR_DEVICE_LOST:
                return Result::DeviceLost;
            case VK_ERROR_FEATURE_NOT_PRESENT:
                return Result::MissingRequiredFeature;
            case VK_ERROR_EXTENSION_NOT_PRESENT:
                return Result::MissingRequiredExtension;
            case VK_ERROR_FORMAT_NOT_SUPPORTED:
                return Result::UnsupportedFormat;
            case VK_ERROR_OUT_OF_DATE_KHR:
                return Result::SwapchainOutOfDate;
            case VK_ERROR_SURFACE_LOST_KHR:
                return Result::SwapchainSurfaceLost;
            default:
                return Result::Unknown;
        }
    }

    // ---------------------------------------------------------------- misc (stages, load/store, index, pitch)
    [[nodiscard]] constexpr VkShaderStageFlags ToVk(ShaderStage s) noexcept
    {
        VkShaderStageFlags r = 0;
        if (HasFlag(s, ShaderStage::Vertex))
            r |= VK_SHADER_STAGE_VERTEX_BIT;
        if (HasFlag(s, ShaderStage::TessControl))
            r |= VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT;
        if (HasFlag(s, ShaderStage::TessEval))
            r |= VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;
        if (HasFlag(s, ShaderStage::Geometry))
            r |= VK_SHADER_STAGE_GEOMETRY_BIT;
        if (HasFlag(s, ShaderStage::Fragment))
            r |= VK_SHADER_STAGE_FRAGMENT_BIT;
        if (HasFlag(s, ShaderStage::Compute))
            r |= VK_SHADER_STAGE_COMPUTE_BIT;
        if (HasFlag(s, ShaderStage::Task))
            r |= VK_SHADER_STAGE_TASK_BIT_EXT;
        if (HasFlag(s, ShaderStage::Mesh))
            r |= VK_SHADER_STAGE_MESH_BIT_EXT;
        if (HasFlag(s, ShaderStage::RayGen))
            r |= VK_SHADER_STAGE_RAYGEN_BIT_KHR;
        if (HasFlag(s, ShaderStage::AnyHit))
            r |= VK_SHADER_STAGE_ANY_HIT_BIT_KHR;
        if (HasFlag(s, ShaderStage::ClosestHit))
            r |= VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR;
        if (HasFlag(s, ShaderStage::Miss))
            r |= VK_SHADER_STAGE_MISS_BIT_KHR;
        if (HasFlag(s, ShaderStage::Intersection))
            r |= VK_SHADER_STAGE_INTERSECTION_BIT_KHR;
        if (HasFlag(s, ShaderStage::Callable))
            r |= VK_SHADER_STAGE_CALLABLE_BIT_KHR;
        return r;
    }

    [[nodiscard]] constexpr VkAttachmentLoadOp ToVk(LoadOp o) noexcept
    {
        switch (o)
        {
            case LoadOp::Load:
                return VK_ATTACHMENT_LOAD_OP_LOAD;
            case LoadOp::Clear:
                return VK_ATTACHMENT_LOAD_OP_CLEAR;
            case LoadOp::DontCare:
                return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        }
        return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    }
    [[nodiscard]] constexpr VkAttachmentStoreOp ToVk(StoreOp o) noexcept
    {
        return o == StoreOp::Store ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
    }
    [[nodiscard]] constexpr VkIndexType ToVk(IndexType t) noexcept
    {
        return t == IndexType::U16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    }

    /// Bytes per texel (uncompressed) or per 4x4 block (BC). 0 for Undefined.
    [[nodiscard]] constexpr uint32_t BytesPerBlock(ImageFormat f) noexcept { return FormatInfoOf(f).bytesPerBlock; }

    /// VkBufferImageCopy::bufferRowLength is in texels; the RHI takes a pitch in bytes (0 = tightly packed).
    [[nodiscard]] constexpr uint32_t RowLengthFromPitch(ImageFormat f, uint32_t pitchBytes) noexcept
    {
        const uint32_t bpb = BytesPerBlock(f);
        if (pitchBytes == 0 || bpb == 0)
            return 0;
        return IsCompressed(f) ? (pitchBytes / bpb) * 4 : pitchBytes / bpb;
    }

} // namespace Amaranth::RHI::Vulkan
