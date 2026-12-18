#include "GBufferPass.hpp"

#include <Assets/Materials/MaterialAsset.hpp>
#include <Rendering/RHI/Pipelines/RenderPipelineBuilder.hpp>
#include <Rendering/SharedSamplers.hpp>
#include <Rendering/Visuals/Material/TextureUtil.hpp>

#include <span>
#include <tracy/Tracy.hpp>

#include "LitMeshSFERenderpass.hpp" // reuses MeshMaterial and LitPushConstants

namespace SF::Engine
{
    GBufferPass::GBufferPass(LightManager &lightManager) : lm_(lightManager)
    {
        fallbackWhite_  = Make1x1Image(255, 255, 255, 255); // albedo / pbr / emissive
        fallbackNormal_ = Make1x1Image(128, 128, 255, 255); // flat tangent-space normal
    }

    void GBufferPass::Declare(PassBuilder &b)
    {
        const auto desc = [](const RHI::ImageFormat format)
        {
            GraphImageDesc d;
            d.format = format;
            return d;
        };

        RHI::ImageFormat depthFormat = Image::FindSupportedFormat(
                {RHI::ImageFormat::D32Float, RHI::ImageFormat::D32FloatS8Uint, RHI::ImageFormat::D24UnormS8Uint},
                RHI::ImageUsageFlags::DepthStencil | RHI::ImageUsageFlags::Sampled);
        if (depthFormat == RHI::ImageFormat::Undefined)
            depthFormat = RHI::ImageFormat::D32Float;

        albedo_ = b.CreateColor(b.NewImage("gbuf_albedo", desc(RHI::ImageFormat::RGBA8Unorm)), 0);
        normal_ = b.CreateColor(b.NewImage("gbuf_normal", desc(RHI::ImageFormat::RG16Snorm)), 1);
        pbr_    = b.CreateColor(b.NewImage("gbuf_pbr", desc(RHI::ImageFormat::RGBA8Unorm)), 2);
        depth_  = b.CreateDepth(b.NewImage("gbuf_depth", desc(depthFormat))); // reverse-Z: cleared to 0

        // A G-buffer must overwrite, never blend. The default blend (premultiplied alpha) would accumulate every
        // attachment whose shader-output alpha isn't 1 onto the clear value / previous overdraw: gbuf_pbr's alpha is
        // emission, and gbuf_normal is a 2-channel RG output with no defined alpha at all.
        pipeline_ = RenderPipelineBuilder()
                            .Shader("Shaders/Lighting/GBuffer.shader")
                            .VertexInput(Vertex::GetVertexInput())
                            .Depth(RhiRenderPipeline::Depth::ReadWrite)
                            .CullMode(RHI::CullMode::Back)
                            .FrontFace(RHI::FrontFace::CounterClockwise)
                            .Blend(RhiRenderPipeline::Blend::Opaque)
                            .Create(b.Targets());

        // GBuffer.shader declares its material inputs as plain Texture2D (bindings 1-4) plus one separate
        // SamplerState (binding 5), not combined image-samplers.
        materialSets_ = std::make_unique<MaterialSetCache>(
                *pipeline_,
                [this](const MaterialKey &key, std::vector<RHI::BindGroupEntry> &out)
                {
                    out.push_back(lm_.GetFrameUBO().GetBindEntry(0));
                    for (uint32_t i = 0; i < 4; ++i)
                        out.push_back(key.textures[i]->GetBindEntry(1 + i, RHI::DescriptorType::SampledImage));

                    RHI::BindGroupEntry sampler;
                    sampler.binding = 5;
                    sampler.type    = RHI::DescriptorType::Sampler;
                    sampler.sampler = SharedSamplers::GetLinearRepeatSampler();
                    out.push_back(sampler);
                });
    }

    void GBufferPass::Submit(Model &mesh, MaterialAsset &material, const Mat4 &transform)
    {
        drawList_.push_back({mesh, material, transform});
    }

    void GBufferPass::Execute(PassContext &ctx)
    {
        ZoneScopedN("GBufferPass::Execute");
        if (drawList_.empty())
            return;
        ZoneValue(static_cast<uint64_t>(drawList_.size()));

        RHI::CommandList &cmd = ctx.Cmd();
        pipeline_->Bind(cmd);
        SharedSamplers::Bind(cmd, 1);
        materialSets_->BeginFrame();

        const auto texture = [](const std::shared_ptr<Bitmap> &bitmap, const Image *fallback)
        {
            const Image *t = GpuTexture(bitmap);
            return t ? t : fallback;
        };

        for (const auto &[mesh, material, transform]: drawList_)
        {
            MaterialKey key;
            key.textures = {texture(material.albedo.Get(), fallbackWhite_.get()),
                            texture(material.normal.Get(), fallbackNormal_.get()),
                            texture(material.pbr.Get(), fallbackWhite_.get()),
                            texture(material.emissive.Get(), fallbackWhite_.get())};

            materialSets_->Get(key).Bind(cmd);

            LitPushConstants pc{};
            pc.model           = transform;
            pc.baseColor       = material.baseColor.AsVec4();
            pc.roughnessFactor = material.roughnessFactor;
            pc.metallicFactor  = material.metallicFactor;
            pc.aoFactor        = material.aoFactor;
            pc.emissiveFactor  = material.emissiveFactor;

            cmd.PushConstants(RHI::ShaderStage::Vertex | RHI::ShaderStage::Fragment, 0,
                              std::as_bytes(std::span(&pc, 1)));

            mesh.Draw(cmd);
        }
    }
} // namespace SF::Engine
