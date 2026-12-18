#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <Core/Patterns.hpp>

#include "RhiRenderPipeline.hpp"

namespace SF::Engine
{
    using RenderPipelineDesc = RhiRenderPipeline::Desc;

    /**
     * @brief Fluent construction settings for a RhiRenderPipeline.
     *
     * The pipeline does its real work in its constructor, so the finishing step is Create(), which builds it for a
     * set of render target formats. Inside a pass declaration use the pass's own targets so the pipeline can never
     * disagree with the attachments the frame graph binds:
     *
     *   pipeline_ = RenderPipelineBuilder()
     *       .Shader("Shaders/Atmosphere/AtmosphereComposite.shader")
     *       .Depth(RhiRenderPipeline::Depth::None)
     *       .CullMode(RHI::CullMode::None)
     *       .Create(b.Targets());
     *
     * Offscreen / LUT-bake pipelines are no different from scene pipelines: there is no render pass to supply,
     * just the formats of the images being rendered into.
     */
    class RenderPipelineBuilder : public BuilderPattern<RenderPipelineBuilder, RenderPipelineDesc>
    {
    public:
        RenderPipelineBuilder &Shader(std::filesystem::path path)
        {
            m_Product.shaderPath = std::move(path);
            return Self();
        }

        RenderPipelineBuilder &VertexInput(Shader::VertexInput input)
        {
            m_Product.vertexInputs.push_back(std::move(input));
            return Self();
        }

        RenderPipelineBuilder &VertexInputs(std::vector<Shader::VertexInput> inputs)
        {
            m_Product.vertexInputs = std::move(inputs);
            return Self();
        }

        RenderPipelineBuilder &Define(std::string name, std::string value = "")
        {
            m_Product.defines.emplace_back(std::move(name), std::move(value));
            return Self();
        }

        RenderPipelineBuilder &Defines(std::vector<Shader::Define> defines)
        {
            m_Product.defines = std::move(defines);
            return Self();
        }

        RenderPipelineBuilder &Depth(const RhiRenderPipeline::Depth depth)
        {
            m_Product.depth = depth;
            return Self();
        }

        RenderPipelineBuilder &Topology(const RHI::PrimitiveTopology topology)
        {
            m_Product.topology = topology;
            return Self();
        }

        RenderPipelineBuilder &PolygonMode(const RHI::PolygonMode mode)
        {
            m_Product.polygonMode = mode;
            return Self();
        }

        RenderPipelineBuilder &CullMode(const RHI::CullMode mode)
        {
            m_Product.cullMode = mode;
            return Self();
        }

        RenderPipelineBuilder &FrontFace(const RHI::FrontFace face)
        {
            m_Product.frontFace = face;
            return Self();
        }

        /// Bind layout appended after set 0 (own) and set 1 (shared samplers).
        RenderPipelineBuilder &AdditionalLayout(RHI::RhiBindLayout layout)
        {
            m_Product.additionalLayouts.push_back(layout);
            return Self();
        }

        RenderPipelineBuilder &AdditionalLayouts(std::vector<RHI::RhiBindLayout> layouts)
        {
            m_Product.additionalLayouts = std::move(layouts);
            return Self();
        }

        RenderPipelineBuilder &Blend(const RhiRenderPipeline::Blend blend)
        {
            m_Product.blend = blend;
            return Self();
        }

        /// Only consulted with Blend(Blend::Custom): exactly one entry per colour attachment.
        RenderPipelineBuilder &BlendStates(std::vector<RHI::BlendAttachment> states)
        {
            m_Product.blendStates = std::move(states);
            return Self();
        }

        RenderPipelineBuilder &PatchControlPoints(const uint32_t n)
        {
            m_Product.patchControlPoints = n;
            return Self();
        }

        /// Builds the pipeline for the given attachment formats (normally `PassBuilder::Targets()`).
        [[nodiscard]] std::unique_ptr<RhiRenderPipeline> Create(RenderTargetFormats targets) const
        {
            return std::make_unique<RhiRenderPipeline>(std::move(targets), m_Product);
        }
    };
} // namespace SF::Engine
