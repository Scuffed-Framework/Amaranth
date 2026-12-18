#pragma once

#include <memory>
#include <string>
#include <vector>

#include <Core/Patterns.hpp>

#include "ComputePipeline.hpp"

namespace SF::Engine
{
    /// Settings for a ComputePipeline; the builder's Create() constructs it.
    struct ComputePipelineDesc
    {
        std::filesystem::path shaderStage;
        std::string entry; // empty = the file's first compute entry point
        std::vector<Shader::Define> defines;
        std::vector<RHI::RhiBindLayout> additionalLayouts;
        UVec3 localSize{16, 16, 1};
    };

    /**
     * @brief Fluent construction settings for a ComputePipeline.
     *
     *   auto pipeline = ComputePipelineBuilder()
     *       .Shader("Shaders/Atmosphere/Atmosphere.shader")
     *       .LocalSize(8, 8, 1)
     *       .Create();
     */
    class ComputePipelineBuilder : public BuilderPattern<ComputePipelineBuilder, ComputePipelineDesc>
    {
    public:
        ComputePipelineBuilder &Shader(std::filesystem::path shaderStage)
        {
            m_Product.shaderStage = std::move(shaderStage);
            return Self();
        }

        ComputePipelineBuilder &Entry(std::string entryPoint)
        {
            m_Product.entry = std::move(entryPoint);
            return Self();
        }

        ComputePipelineBuilder &Define(std::string name, std::string value = "")
        {
            m_Product.defines.emplace_back(std::move(name), std::move(value));
            return Self();
        }

        ComputePipelineBuilder &Defines(std::vector<Shader::Define> defines)
        {
            m_Product.defines = std::move(defines);
            return Self();
        }

        ComputePipelineBuilder &AdditionalLayout(RHI::RhiBindLayout layout)
        {
            m_Product.additionalLayouts.push_back(layout);
            return Self();
        }

        ComputePipelineBuilder &AdditionalLayouts(std::vector<RHI::RhiBindLayout> layouts)
        {
            m_Product.additionalLayouts = std::move(layouts);
            return Self();
        }

        ComputePipelineBuilder &LocalSize(UVec3 size)
        {
            m_Product.localSize = size;
            return Self();
        }

        ComputePipelineBuilder &LocalSize(uint32_t x, uint32_t y, uint32_t z = 1)
        {
            m_Product.localSize = {x, y, z};
            return Self();
        }

        [[nodiscard]] std::unique_ptr<ComputePipeline> Create() const
        {
            return std::make_unique<ComputePipeline>(m_Product.shaderStage, m_Product.defines,
                                                     m_Product.additionalLayouts, m_Product.localSize,
                                                     m_Product.entry);
        }
    };
} // namespace SF::Engine
