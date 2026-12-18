#include "FullscreenPass.hpp"

#include <Rendering/RHI/Pipelines/RenderPipelineBuilder.hpp>
#include <Rendering/SharedSamplers.hpp>

namespace SF::Engine
{
    FullscreenPass::FullscreenPass(std::string sourceImage, std::filesystem::path shaderPath) :
        sourceImage_(std::move(sourceImage)), shaderPath_(std::move(shaderPath))
    {
    }

    void FullscreenPass::Declare(PassBuilder &b)
    {
        const ResourceHandle source = b.Read(b.Get(sourceImage_), ResourceUsage::SampledTexture);

        // Writing the backbuffer makes this pass a cull root. Declared before the pipeline is built so Targets()
        // carries the backbuffer format.
        b.WriteColor(b.Backbuffer(), 0);

        pipeline_ = RenderPipelineBuilder()
                            .Shader(shaderPath_)
                            .Depth(RhiRenderPipeline::Depth::None)
                            .CullMode(RHI::CullMode::None) // single wound triangle
                            .FrontFace(RHI::FrontFace::CounterClockwise)
                            .Blend(RhiRenderPipeline::Blend::Opaque)
                            .Create(b.Targets());

        bindings_ = std::make_unique<GraphBindGroup>(*pipeline_, b.Graph());
        bindings_->SampledWith(1, source, SharedSamplers::GetLinearClampSampler(), RHI::ImageLayout::ShaderReadOnly);
    }

    void FullscreenPass::Execute(PassContext &ctx)
    {
        RHI::CommandList &cmd = ctx.Cmd();
        pipeline_->Bind(cmd);
        bindings_->Bind(cmd);
        cmd.Draw(3, 1, 0, 0);
    }
} // namespace SF::Engine
