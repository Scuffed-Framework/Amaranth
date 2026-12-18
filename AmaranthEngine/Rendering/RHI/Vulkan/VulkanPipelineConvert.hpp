#pragma once
#ifndef VK_NO_PROTOTYPES
    #define VK_NO_PROTOTYPES
#endif
#include <volk.h>

#ifdef None
    #undef None
#endif

#include <Rendering/RHI/Descs.hpp>

// Pipeline / descriptor related RHI <-> Vulkan conversions.
namespace Amaranth::RHI::Vulkan
{
    [[nodiscard]] constexpr VkDescriptorType ToVk(DescriptorType t) noexcept
    {
        switch (t)
        {
            case DescriptorType::Sampler:
                return VK_DESCRIPTOR_TYPE_SAMPLER;
            case DescriptorType::CombinedImageSampler:
                return VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            case DescriptorType::SampledImage:
                return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            case DescriptorType::StorageImage:
                return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            case DescriptorType::UniformBuffer:
                return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            case DescriptorType::StorageBuffer:
                return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            case DescriptorType::UniformBufferDynamic:
                return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
            case DescriptorType::StorageBufferDynamic:
                return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
            case DescriptorType::InputAttachment:
                return VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
            case DescriptorType::AccelerationStructure:
                return VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
            case DescriptorType::UniformTexelBuffer:
                return VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
            case DescriptorType::StorageTexelBuffer:
                return VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER;
        }
        return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    }

    [[nodiscard]] constexpr bool IsDynamic(DescriptorType t) noexcept
    {
        return t == DescriptorType::UniformBufferDynamic || t == DescriptorType::StorageBufferDynamic;
    }
    [[nodiscard]] constexpr bool IsBufferDescriptor(DescriptorType t) noexcept
    {
        return t == DescriptorType::UniformBuffer || t == DescriptorType::StorageBuffer || IsDynamic(t);
    }

    [[nodiscard]] constexpr VkPrimitiveTopology ToVk(PrimitiveTopology t) noexcept
    {
        switch (t)
        {
            case PrimitiveTopology::PointList:
                return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
            case PrimitiveTopology::LineList:
                return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
            case PrimitiveTopology::LineStrip:
                return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
            case PrimitiveTopology::TriangleList:
                return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            case PrimitiveTopology::TriangleStrip:
                return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
            case PrimitiveTopology::PatchList:
                return VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
        }
        return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    }

    [[nodiscard]] constexpr VkPolygonMode ToVk(PolygonMode m) noexcept
    {
        switch (m)
        {
            case PolygonMode::Fill:
                return VK_POLYGON_MODE_FILL;
            case PolygonMode::Line:
                return VK_POLYGON_MODE_LINE;
            case PolygonMode::Point:
                return VK_POLYGON_MODE_POINT;
        }
        return VK_POLYGON_MODE_FILL;
    }

    [[nodiscard]] constexpr VkCullModeFlags ToVk(CullMode m) noexcept
    {
        switch (m)
        {
            case CullMode::None:
                return VK_CULL_MODE_NONE;
            case CullMode::Front:
                return VK_CULL_MODE_FRONT_BIT;
            case CullMode::Back:
                return VK_CULL_MODE_BACK_BIT;
        }
        return VK_CULL_MODE_NONE;
    }

    [[nodiscard]] constexpr VkFrontFace ToVk(FrontFace f) noexcept
    {
        return f == FrontFace::CounterClockwise ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
    }

    [[nodiscard]] constexpr VkStencilOp ToVk(StencilOp o) noexcept
    {
        switch (o)
        {
            case StencilOp::Keep:
                return VK_STENCIL_OP_KEEP;
            case StencilOp::Zero:
                return VK_STENCIL_OP_ZERO;
            case StencilOp::Replace:
                return VK_STENCIL_OP_REPLACE;
            case StencilOp::IncrementClamp:
                return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
            case StencilOp::DecrementClamp:
                return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
            case StencilOp::Invert:
                return VK_STENCIL_OP_INVERT;
            case StencilOp::IncrementWrap:
                return VK_STENCIL_OP_INCREMENT_AND_WRAP;
            case StencilOp::DecrementWrap:
                return VK_STENCIL_OP_DECREMENT_AND_WRAP;
        }
        return VK_STENCIL_OP_KEEP;
    }

    [[nodiscard]] constexpr VkBlendFactor ToVk(BlendFactor f) noexcept
    {
        switch (f)
        {
            case BlendFactor::Zero:
                return VK_BLEND_FACTOR_ZERO;
            case BlendFactor::One:
                return VK_BLEND_FACTOR_ONE;
            case BlendFactor::SrcColor:
                return VK_BLEND_FACTOR_SRC_COLOR;
            case BlendFactor::OneMinusSrcColor:
                return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
            case BlendFactor::DstColor:
                return VK_BLEND_FACTOR_DST_COLOR;
            case BlendFactor::OneMinusDstColor:
                return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
            case BlendFactor::SrcAlpha:
                return VK_BLEND_FACTOR_SRC_ALPHA;
            case BlendFactor::OneMinusSrcAlpha:
                return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            case BlendFactor::DstAlpha:
                return VK_BLEND_FACTOR_DST_ALPHA;
            case BlendFactor::OneMinusDstAlpha:
                return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
            case BlendFactor::ConstantColor:
                return VK_BLEND_FACTOR_CONSTANT_COLOR;
            case BlendFactor::OneMinusConstantColor:
                return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
        }
        return VK_BLEND_FACTOR_ONE;
    }

    [[nodiscard]] constexpr VkBlendOp ToVk(BlendOp o) noexcept
    {
        switch (o)
        {
            case BlendOp::Add:
                return VK_BLEND_OP_ADD;
            case BlendOp::Subtract:
                return VK_BLEND_OP_SUBTRACT;
            case BlendOp::ReverseSubtract:
                return VK_BLEND_OP_REVERSE_SUBTRACT;
            case BlendOp::Min:
                return VK_BLEND_OP_MIN;
            case BlendOp::Max:
                return VK_BLEND_OP_MAX;
        }
        return VK_BLEND_OP_ADD;
    }

    [[nodiscard]] constexpr VkColorComponentFlags ToVk(ColorWriteMask m) noexcept
    {
        VkColorComponentFlags r = 0;
        if (HasFlag(m, ColorWriteMask::R))
            r |= VK_COLOR_COMPONENT_R_BIT;
        if (HasFlag(m, ColorWriteMask::G))
            r |= VK_COLOR_COMPONENT_G_BIT;
        if (HasFlag(m, ColorWriteMask::B))
            r |= VK_COLOR_COMPONENT_B_BIT;
        if (HasFlag(m, ColorWriteMask::A))
            r |= VK_COLOR_COMPONENT_A_BIT;
        return r;
    }

    [[nodiscard]] constexpr VkFormat ToVk(VertexFormat f) noexcept
    {
        switch (f)
        {
            case VertexFormat::Float:
                return VK_FORMAT_R32_SFLOAT;
            case VertexFormat::Float2:
                return VK_FORMAT_R32G32_SFLOAT;
            case VertexFormat::Float3:
                return VK_FORMAT_R32G32B32_SFLOAT;
            case VertexFormat::Float4:
                return VK_FORMAT_R32G32B32A32_SFLOAT;
            case VertexFormat::UInt:
                return VK_FORMAT_R32_UINT;
            case VertexFormat::UInt2:
                return VK_FORMAT_R32G32_UINT;
            case VertexFormat::UInt3:
                return VK_FORMAT_R32G32B32_UINT;
            case VertexFormat::UInt4:
                return VK_FORMAT_R32G32B32A32_UINT;
            case VertexFormat::SInt:
                return VK_FORMAT_R32_SINT;
            case VertexFormat::SInt2:
                return VK_FORMAT_R32G32_SINT;
            case VertexFormat::SInt3:
                return VK_FORMAT_R32G32B32_SINT;
            case VertexFormat::SInt4:
                return VK_FORMAT_R32G32B32A32_SINT;
            case VertexFormat::UByte4Norm:
                return VK_FORMAT_R8G8B8A8_UNORM;
            case VertexFormat::UByte4:
                return VK_FORMAT_R8G8B8A8_UINT;
            case VertexFormat::Half2:
                return VK_FORMAT_R16G16_SFLOAT;
            case VertexFormat::Half4:
                return VK_FORMAT_R16G16B16A16_SFLOAT;
        }
        return VK_FORMAT_R32G32B32A32_SFLOAT;
    }

    /// Same scalar kind (float/uint/int) and component count? Used by pipeline validation.
    [[nodiscard]] constexpr bool VertexFormatsCompatible(VertexFormat shader, VertexFormat supplied) noexcept
    {
        auto kind = [](VertexFormat f) -> int
        {
            switch (f)
            {
                case VertexFormat::Float:
                case VertexFormat::Float2:
                case VertexFormat::Float3:
                case VertexFormat::Float4:
                case VertexFormat::UByte4Norm:
                case VertexFormat::Half2:
                case VertexFormat::Half4:
                    return 0;
                case VertexFormat::UInt:
                case VertexFormat::UInt2:
                case VertexFormat::UInt3:
                case VertexFormat::UInt4:
                case VertexFormat::UByte4:
                    return 1;
                default:
                    return 2;
            }
        };
        return kind(shader) == kind(supplied);
    }

} // namespace Amaranth::RHI::Vulkan
