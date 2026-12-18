#include "ForwardTransparentSFERenderpass.hpp"

#include <span>

#include <Rendering/FrameGraph/FrameGraphPass.hpp>
#include <Rendering/RHI/Pipelines/RenderPipelineBuilder.hpp>
#include <Rendering/SharedSamplers.hpp>
#include <Rendering/Visuals/Mesh/Vertex.hpp>

namespace SF::Engine
{
    ForwardTransparentSFERenderpass::ForwardTransparentSFERenderpass(LightManager &lightManager) : lm_(lightManager) {}

    void ForwardTransparentSFERenderpass::Declare(PassBuilder &b)
    {
        const ResourceHandle sceneColor = b.Read(b.Get("hdr_copy"), ResourceUsage::SampledTexture);
        const ResourceHandle depth      = b.ReadDepth(b.Get("gbuf_depth")); // test only; also sampled below
        b.WriteColor(b.Get("hdr"), 0);

        pipeline_ = RenderPipelineBuilder()
                            .Shader("Shaders/Lighting/ForwardTransparent.shader")
                            .VertexInput(Vertex::GetVertexInput())
                            .Depth(RhiRenderPipeline::Depth::Read) // depth test, no depth write
                            .CullMode(RHI::CullMode::None)         // double-sided for glass
                            .FrontFace(RHI::FrontFace::CounterClockwise)
                            .Create(b.Targets());

        bindings_ = std::make_unique<GraphBindGroup>(*pipeline_, b.Graph());
        bindings_->Entry(lm_.GetFrameUBO().GetBindEntry(0))
                .Entry(lm_.GetLightSSBO().GetBindEntry(1))
                .Entry(lm_.GetLightListSSBO().GetBindEntry(2))
                .Entry(lm_.GetLightIndexSSBO().GetBindEntry(3))
                .SampledWith(4, sceneColor, SharedSamplers::GetLinearClampSampler(), RHI::ImageLayout::ShaderReadOnly)
                .SampledWith(5, depth, SharedSamplers::GetNearestClampSampler(),
                             RHI::ImageLayout::DepthStencilReadOnly);
    }

    void ForwardTransparentSFERenderpass::Submit(std::shared_ptr<Mesh> mesh, const TransparentPushConstants &constants)
    {
        drawList_.push_back({std::move(mesh), constants});
    }

    void ForwardTransparentSFERenderpass::Execute(PassContext &ctx)
    {
        if (drawList_.empty())
            return;

        RHI::CommandList &cmd = ctx.Cmd();
        pipeline_->Bind(cmd);
        bindings_->Bind(cmd);

        for (const auto &dc: drawList_)
        {
            cmd.PushConstants(RHI::ShaderStage::Vertex | RHI::ShaderStage::Fragment, 0,
                              std::as_bytes(std::span(&dc.constants, 1)));
            dc.mesh->Draw(cmd);
        }
        drawList_.clear();
    }
} // namespace SF::Engine
