#include "LitMeshSFERenderpass.hpp"

#include <span>

#include <Assets/Materials/MaterialAsset.hpp>
#include <Rendering/RHI/Pipelines/RenderPipelineBuilder.hpp>
#include <Rendering/Visuals/Material/TextureUtil.hpp>

namespace SF::Engine
{
    LitMeshSFERenderpass::LitMeshSFERenderpass(LightManager &lightManager, std::string colorTarget,
                                               std::string depthTarget) :
        lm_(lightManager), colorTarget_(std::move(colorTarget)), depthTarget_(std::move(depthTarget))
    {
        fallbackWhite_  = Make1x1Image(255, 255, 255, 255); // white: albedo / pbr / emissive
        fallbackNormal_ = Make1x1Image(128, 128, 255, 255); // flat normal: tangent-space up
    }

    void LitMeshSFERenderpass::Declare(PassBuilder &b)
    {
        b.WriteColor(b.Get(colorTarget_), 0);
        b.WriteDepth(b.Get(depthTarget_));

        pipeline_ = RenderPipelineBuilder()
                            .Shader("Shaders/Lit.shader")
                            .VertexInput(Vertex::GetVertexInput())
                            .Depth(RhiRenderPipeline::Depth::ReadWrite)
                            .CullMode(RHI::CullMode::Back)
                            .FrontFace(RHI::FrontFace::CounterClockwise)
                            .Create(b.Targets());

        materialSets_ = std::make_unique<MaterialSetCache>(
                *pipeline_,
                [this](const MaterialKey &key, std::vector<RHI::BindGroupEntry> &out)
                {
                    out.push_back(lm_.GetFrameUBO().GetBindEntry(0));
                    out.push_back(lm_.GetLightSSBO().GetBindEntry(1));
                    out.push_back(lm_.GetLightListSSBO().GetBindEntry(2));
                    out.push_back(lm_.GetLightIndexSSBO().GetBindEntry(3));
                    for (uint32_t i = 0; i < 4; ++i)
                        out.push_back(key.textures[i]->GetBindEntry(4 + i, RHI::DescriptorType::CombinedImageSampler));
                });
    }

    void LitMeshSFERenderpass::Submit(Model &mesh, MaterialAsset &material, const Mat4 &transform)
    {
        drawList_.push_back({mesh, material, transform});
    }

    void LitMeshSFERenderpass::Submit(const MeshInstance &instance)
    {
        drawList_.push_back({instance.mesh, instance.material, instance.transform});
    }

    void LitMeshSFERenderpass::Execute(PassContext &ctx)
    {
        if (drawList_.empty())
            return;

        RHI::CommandList &cmd = ctx.Cmd();
        pipeline_->Bind(cmd);
        materialSets_->BeginFrame();

        const auto texture = [](const std::shared_ptr<Bitmap> &bitmap, const Image *fallback)
        {
            const Image *t = GpuTexture(bitmap);
            return t ? t : fallback;
        };

        for (const auto &dc: drawList_)
        {
            MaterialKey key;
            key.textures = {texture(dc.material.albedo.Get(), fallbackWhite_.get()),
                            texture(dc.material.normal.Get(), fallbackNormal_.get()),
                            texture(dc.material.pbr.Get(), fallbackWhite_.get()),
                            texture(dc.material.emissive.Get(), fallbackWhite_.get())};
            materialSets_->Get(key).Bind(cmd);

            LitPushConstants pc{};
            pc.model           = dc.transform;
            pc.baseColor       = dc.material.baseColor.AsVec4();
            pc.roughnessFactor = dc.material.roughnessFactor;
            pc.metallicFactor  = dc.material.metallicFactor;
            pc.aoFactor        = dc.material.aoFactor;
            pc.emissiveFactor  = dc.material.emissiveFactor;

            cmd.PushConstants(RHI::ShaderStage::Vertex | RHI::ShaderStage::Fragment, 0,
                              std::as_bytes(std::span(&pc, 1)));

            dc.mesh.Draw(cmd);
        }

        drawList_.clear();
    }
} // namespace SF::Engine
