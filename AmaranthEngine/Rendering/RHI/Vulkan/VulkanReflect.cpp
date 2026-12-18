#include "VulkanReflect.hpp"

#include <algorithm>
#include <cstring>

#include <spirv_reflect.h>

namespace Amaranth::RHI::Vulkan
{
    namespace
    {
        DescriptorType FromReflect(SpvReflectDescriptorType t)
        {
            switch (t)
            {
                case SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLER:
                    return DescriptorType::Sampler;
                case SPV_REFLECT_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
                    return DescriptorType::CombinedImageSampler;
                case SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
                    return DescriptorType::SampledImage;
                case SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_IMAGE:
                    return DescriptorType::StorageImage;
                case SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
                    return DescriptorType::UniformTexelBuffer;
                case SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
                    return DescriptorType::StorageTexelBuffer;
                case SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
                    return DescriptorType::UniformBuffer;
                case SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_BUFFER:
                    return DescriptorType::StorageBuffer;
                case SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
                    return DescriptorType::UniformBufferDynamic;
                case SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
                    return DescriptorType::StorageBufferDynamic;
                case SPV_REFLECT_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
                    return DescriptorType::InputAttachment;
                case SPV_REFLECT_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR:
                    return DescriptorType::AccelerationStructure;
                default:
                    return DescriptorType::UniformBuffer;
            }
        }

        VertexFormat FromReflect(SpvReflectFormat f)
        {
            switch (f)
            {
                case SPV_REFLECT_FORMAT_R32_SFLOAT:
                    return VertexFormat::Float;
                case SPV_REFLECT_FORMAT_R32G32_SFLOAT:
                    return VertexFormat::Float2;
                case SPV_REFLECT_FORMAT_R32G32B32_SFLOAT:
                    return VertexFormat::Float3;
                case SPV_REFLECT_FORMAT_R32G32B32A32_SFLOAT:
                    return VertexFormat::Float4;
                case SPV_REFLECT_FORMAT_R32_UINT:
                    return VertexFormat::UInt;
                case SPV_REFLECT_FORMAT_R32G32_UINT:
                    return VertexFormat::UInt2;
                case SPV_REFLECT_FORMAT_R32G32B32_UINT:
                    return VertexFormat::UInt3;
                case SPV_REFLECT_FORMAT_R32G32B32A32_UINT:
                    return VertexFormat::UInt4;
                case SPV_REFLECT_FORMAT_R32_SINT:
                    return VertexFormat::SInt;
                case SPV_REFLECT_FORMAT_R32G32_SINT:
                    return VertexFormat::SInt2;
                case SPV_REFLECT_FORMAT_R32G32B32_SINT:
                    return VertexFormat::SInt3;
                case SPV_REFLECT_FORMAT_R32G32B32A32_SINT:
                    return VertexFormat::SInt4;
                case SPV_REFLECT_FORMAT_R16G16_SFLOAT:
                    return VertexFormat::Half2;
                case SPV_REFLECT_FORMAT_R16G16B16A16_SFLOAT:
                    return VertexFormat::Half4;
                default:
                    return VertexFormat::Float4;
            }
        }
    } // namespace

    ShaderReflection ReflectSpirv(std::span<const std::byte> spirv, ShaderStage stage, std::string_view entry)
    {
        ShaderReflection out;

        SpvReflectShaderModule module = {};
        if (spvReflectCreateShaderModule(spirv.size(), spirv.data(), &module) != SPV_REFLECT_RESULT_SUCCESS)
            return out; // valid == false: pipeline validation is skipped for this shader

        // ---- descriptor bindings
        uint32_t count = 0;
        spvReflectEnumerateDescriptorBindings(&module, &count, nullptr);
        std::vector<SpvReflectDescriptorBinding *> bindings(count);
        spvReflectEnumerateDescriptorBindings(&module, &count, bindings.data());
        for (const SpvReflectDescriptorBinding *b: bindings)
        {
            ReflectedBinding rb;
            rb.name      = b->name ? b->name : "";
            rb.set       = b->set;
            rb.binding   = b->binding;
            rb.type      = FromReflect(b->descriptor_type);
            rb.unbounded = b->count == 0; // runtime array (bindless)
            rb.count     = b->count;
            rb.stages    = stage;
            // Buffer blocks: member layout for UniformHandler / StorageHandler.
            if (b->descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER ||
                b->descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_BUFFER ||
                b->descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC ||
                b->descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC)
            {
                ReflectedBlock blk;
                blk.name    = (b->block.name && *b->block.name) ? b->block.name : rb.name;
                blk.set     = b->set;
                blk.binding = b->binding;
                blk.size    = b->block.size;
                blk.type    = rb.type;
                blk.stages  = stage;
                for (uint32_t m = 0; m < b->block.member_count; ++m)
                {
                    const SpvReflectBlockVariable &mem = b->block.members[m];
                    blk.members.push_back({mem.name ? mem.name : "", mem.offset, mem.size});
                }
                out.blocks.push_back(std::move(blk));
            }
            out.bindings.push_back(std::move(rb));
        }

        // ---- push constants: one merged range covering every block
        count = 0;
        spvReflectEnumeratePushConstantBlocks(&module, &count, nullptr);
        std::vector<SpvReflectBlockVariable *> blocks(count);
        spvReflectEnumeratePushConstantBlocks(&module, &count, blocks.data());
        if (!blocks.empty())
        {
            uint32_t lo = ~0u, hi = 0;
            for (const SpvReflectBlockVariable *blk: blocks)
            {
                lo = std::min(lo, blk->absolute_offset);
                hi = std::max(hi, blk->absolute_offset + blk->padded_size);
            }
            out.pushConstants = {stage, lo, hi - lo};
            for (const SpvReflectBlockVariable *blk: blocks)
            {
                if (out.pushConstantName.empty() && blk->name)
                    out.pushConstantName = blk->name;
                for (uint32_t m = 0; m < blk->member_count; ++m)
                {
                    const SpvReflectBlockVariable &mem = blk->members[m];
                    out.pushConstantMembers.push_back({mem.name ? mem.name : "", mem.absolute_offset, mem.size});
                }
            }
        }

        // ---- vertex inputs (user attributes only; built-ins like gl_VertexIndex have no location)
        if (HasFlag(stage, ShaderStage::Vertex))
        {
            count = 0;
            spvReflectEnumerateInputVariables(&module, &count, nullptr);
            std::vector<SpvReflectInterfaceVariable *> inputs(count);
            spvReflectEnumerateInputVariables(&module, &count, inputs.data());
            for (const SpvReflectInterfaceVariable *v: inputs)
            {
                if (v->decoration_flags & SPV_REFLECT_DECORATION_BUILT_IN)
                    continue;
                out.vertexInputs.push_back({v->name ? v->name : "", v->location, FromReflect(v->format)});
            }
            std::sort(out.vertexInputs.begin(), out.vertexInputs.end(),
                      [](const auto &a, const auto &b) { return a.location < b.location; });
        }

        // ---- local size
        for (uint32_t i = 0; i < module.entry_point_count; ++i)
        {
            const SpvReflectEntryPoint &ep = module.entry_points[i];
            if (entry.empty() || entry == ep.name || module.entry_point_count == 1)
            {
                out.localSize[0] = ep.local_size.x;
                out.localSize[1] = ep.local_size.y;
                out.localSize[2] = ep.local_size.z;
                break;
            }
        }

        out.valid = true;
        spvReflectDestroyShaderModule(&module);
        return out;
    }

} // namespace Amaranth::RHI::Vulkan
