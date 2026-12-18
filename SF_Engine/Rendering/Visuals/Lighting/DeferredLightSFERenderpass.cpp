#include "DeferredLightSFERenderpass.hpp"

#include <Rendering/FrameGraph/FrameGraphPass.hpp>
#include <Rendering/RHI/Pipelines/RenderPipelineBuilder.hpp>
#include <Rendering/SharedSamplers.hpp>

namespace SF::Engine
{
    DeferredLightSFERenderpass::DeferredLightSFERenderpass(LightManager &lightManager) : lm_(lightManager) {}

    void DeferredLightSFERenderpass::Declare(PassBuilder &b)
    {
        const ResourceHandle albedo = b.Read(b.Get("gbuf_albedo"), ResourceUsage::SampledTexture);
        const ResourceHandle normal = b.Read(b.Get("gbuf_normal"), ResourceUsage::SampledTexture);
        const ResourceHandle pbr    = b.Read(b.Get("gbuf_pbr"), ResourceUsage::SampledTexture);
        const ResourceHandle depth  = b.Read(b.Get("gbuf_depth"), ResourceUsage::SampledTexture);

        GraphImageDesc hdr;
        hdr.format = RHI::ImageFormat::RGBA16Float;
        hdr_       = b.CreateColor(b.NewImage("hdr", hdr), 0, {0.0f, 0.0f, 0.0f, 1.0f});

        // Fullscreen triangle: no vertex input, no depth
        pipeline_ = RenderPipelineBuilder()
                            .Shader("Shaders/Lighting/DeferredLight.shader")
                            .Depth(RhiRenderPipeline::Depth::None)
                            .CullMode(RHI::CullMode::None)
                            .FrontFace(RHI::FrontFace::CounterClockwise)
                            .Create(b.Targets());

        RHI::BindGroupEntry sampler;
        sampler.binding = 8;
        sampler.type    = RHI::DescriptorType::Sampler;
        sampler.sampler = SharedSamplers::GetLinearRepeatSampler();

        bindings_ = std::make_unique<GraphBindGroup>(*pipeline_, b.Graph());
        bindings_->Entry(lm_.GetFrameUBO().GetBindEntry(0))
                .Entry(lm_.GetLightSSBO().GetBindEntry(1))
                .Entry(lm_.GetLightListSSBO().GetBindEntry(2))
                .Entry(lm_.GetLightIndexSSBO().GetBindEntry(3))
                .Sampled(4, albedo)
                .Sampled(5, normal)
                .Sampled(6, pbr)
                .Sampled(7, depth)
                .Entry(sampler);
    }

    void DeferredLightSFERenderpass::Execute(PassContext &ctx)
    {
        RHI::CommandList &cmd = ctx.Cmd();
        pipeline_->Bind(cmd);
        bindings_->Bind(cmd);
        SharedSamplers::Bind(cmd, 1);
        cmd.Draw(3, 1, 0, 0);
    }
} // namespace SF::Engine
