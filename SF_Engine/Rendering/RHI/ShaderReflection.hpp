#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "Descs.hpp"
#include "Result.hpp"

// Backend-neutral shader reflection. A backend fills this when a shader module is created (Vulkan: from SPIR-V
// via spirv-reflect; D3D12: from the DXIL/HLSL produced by the same Slang pipeline). Engine code builds bind
// layouts and validates pipelines against it without knowing which API produced it.

namespace SF::RHI
{
    class Device;

    struct ReflectedBinding
    {
        std::string name;
        uint32_t set     = 0;
        uint32_t binding = 0;
        DescriptorType type = DescriptorType::UniformBuffer;
        uint32_t count      = 1;     // array size; 0 with `unbounded` set
        bool unbounded      = false; // runtime-sized array (bindless)
        ShaderStage stages  = ShaderStage::None;
    };

    struct ReflectedVertexInput
    {
        std::string name;
        uint32_t location   = 0;
        VertexFormat format = VertexFormat::Float4;
    };

    struct ShaderReflection
    {
        std::vector<ReflectedBinding> bindings;
        std::vector<ReflectedVertexInput> vertexInputs; // vertex stage only
        PushConstantRange pushConstants{};              // size == 0 -> none
        uint32_t localSize[3] = {0, 0, 0};              // compute / mesh / task
        bool valid            = false;                  // false if reflection was unavailable (validation is skipped)
    };

    /// Merges the reflected bindings of `shaders` that live in `set` into one bind layout, OR-ing stage masks.
    /// Conflicting types for the same binding fail with PipelineIncompatible. `extraFlags` is applied to every entry
    /// (e.g. BindingFlags::UpdateAfterBind to match the engine's historical "all sets are update-after-bind").
    [[nodiscard]] Expected<RhiBindLayout> CreateBindLayoutFromShaders(Device &device, std::span<const RhiShader> shaders,
                                                                      uint32_t set,
                                                                      BindingFlags extraFlags = BindingFlags::None,
                                                                      const char *debugName   = nullptr);

    /// Same merge, but returns the entries instead of creating a layout (for callers that tweak them first).
    [[nodiscard]] Expected<std::vector<BindLayoutEntry>> MergeReflectedBindings(Device &device,
                                                                                std::span<const RhiShader> shaders,
                                                                                uint32_t set,
                                                                                BindingFlags extraFlags = BindingFlags::None);

} // namespace SF::RHI
