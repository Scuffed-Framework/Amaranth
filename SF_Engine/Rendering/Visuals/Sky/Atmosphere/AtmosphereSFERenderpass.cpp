#include "AtmosphereSFERenderpass.hpp"

#include <Rendering/RHI/Pipelines/RenderPipelineBuilder.hpp>
#include <Rendering/SharedSamplers.hpp>

namespace SF::Engine
{
    AtmosphereSFERenderpass::AtmosphereSFERenderpass(std::string name, const AtmosphereParams &params) :
        name_(std::move(name)), params_(params)
    {
        ubo_ = std::make_unique<UniformBuffer>(sizeof(AtmosphereFrameUBO));
    }

    void AtmosphereSFERenderpass::Declare(PassBuilder &b)
    {
        using U = ResourceUsage;

        const ResourceHandle depth = b.Read(b.Get("gbuf_depth"), U::SampledTexture);

        // The LUTs are re-baked here every frame, then sampled by atmo_cs below (hence General while the pass runs).
        const ResourceHandle skyView = b.Write(b.Get("skyview_lut"), U::StorageWrite);
        const ResourceHandle apColor = b.Write(b.Get("aerial_color"), U::StorageWrite);
        const ResourceHandle apTrans = b.Write(b.Get("aerial_trans"), U::StorageWrite);
        const ResourceHandle apRange = b.Write(b.Get("aerial_range"), U::StorageWrite);

        // Private compute output (never "hdr"), view-sized so the graph reallocates it with the window.
        GraphImageDesc color;
        color.format = RHI::ImageFormat::RGBA16Float;
        atmoColor_   = b.Create(b.NewImage("atmo_color_" + name_, color), U::StorageWrite);

        // NOTE: entry point renamed vertex/fragment "atmo_vs"/"atmo_fs" -> compute "atmo_cs" now that
        // Atmosphere.shader is a [numthreads(8,8,1)] kernel.
        pipeline_ = std::make_unique<ComputePipeline>("Shaders/Atmosphere/Atmosphere.shader"_asset);

        AtmoLUTs &luts = AtmoLUTs::Get();

        bindings_ = std::make_unique<GraphBindGroup>(*pipeline_, b.Graph());
        bindings_->Entry(ubo_->GetBindEntry(0))
                .Entry(luts.GetTransmittanceLUT()->GetTexture()->GetBindEntry(
                        1, RHI::DescriptorType::CombinedImageSampler))
                .SampledWith(2, skyView, luts.GetSkyViewLUT()->GetTexture()->GetSampler(), RHI::ImageLayout::General)
                .SampledWith(3, apColor, luts.GetAerialPerspectiveLUT()->GetAerialPerspectiveColorRGBTransR()->GetSampler(),
                             RHI::ImageLayout::General)
                .SampledWith(4, apTrans, luts.GetAerialPerspectiveLUT()->GetAerialPerspectiveTransGB()->GetSampler(),
                             RHI::ImageLayout::General)
                .SampledWith(5, apRange, luts.GetAerialPerspectiveLUT()->GetAerialPerspectiveRange()->GetSampler(),
                             RHI::ImageLayout::General)
                .SampledWith(6, depth, SharedSamplers::GetNearestClampSampler(), RHI::ImageLayout::ShaderReadOnly)
                .Storage(7, atmoColor_);
    }

    void AtmosphereSFERenderpass::SetFrameData(const Mat4 &invProj, const Mat4 &invView, const Vec3 &cameraPos,
                                               const Vec3 &planetPos, const Vec3 &sunDir, Vec2 screenSize)
    {
        const Vec3 sd = glm::length(sunDir) > 1e-6f ? normalize(sunDir) : Vec3(0.577f, 0.577f, 0.577f);

        const float ruToM = params_.bottomRadius / params_.renderUnitRadius;
        Vec3 viewPosSI    = Vec3((glm::dvec3(cameraPos) - glm::dvec3(planetPos)) * static_cast<double>(ruToM));

        frameData_.invProj          = invProj;
        frameData_.invView          = invView;
        frameData_.cameraPos        = Vec4(viewPosSI, 0.0f);
        frameData_.planetPos        = Vec4(0.0f);
        frameData_.sunDir           = Vec4(sd, params_.sunIntensity);
        frameData_.bottomRadius     = params_.bottomRadius;
        frameData_.topRadius        = params_.topRadius;
        frameData_.renderUnitRadius = params_.renderUnitRadius;
        frameData_.screenSize       = screenSize;
        frameData_.sunCol           = Vec3(1);

        SkyViewPushConstants svp{};
        svp.sunDir       = Vec4(sd, params_.sunIntensity);
        svp.camPos       = Vec4(viewPosSI, 0);
        svp.bottomRadius = params_.bottomRadius;
        svp.topRadius    = params_.topRadius;
        svp.pad0_        = Vec4(0);
        AtmoLUTs::Get().GetSkyViewLUT()->SetParams(svp);
    }

    void AtmosphereSFERenderpass::Execute(PassContext &ctx)
    {
        const GraphImage out = ctx.Get(atmoColor_);
        if (!out)
            return;

        // Dispatch exactly the private RT's extent (the kernel indexes frameData_.screenSize).
        frameData_.screenSize = Vec2(static_cast<float>(out.width), static_cast<float>(out.height));
        ubo_->Update(frameData_);

        RHI::CommandList &cmd = ctx.Cmd();

        AtmoLUTs::Get().GetSkyViewLUT()->Record(cmd);
        AtmoLUTs::Get().GetAerialPerspectiveLUT()->Record(cmd, frameData_);

        // atmo_cs samples what the two bakes just wrote.
        ctx.StorageBarrier();

        pipeline_->Bind(cmd);
        bindings_->Bind(cmd);
        pipeline_->Dispatch(cmd, UVec3{out.width, out.height, 1u}, {/*LOCAL_X=*/8, /*LOCAL_Y=*/8, /*LOCAL_Z=*/1});
    }

    // ------------------------------------------------------------------------------------------------------------
    // Composite
    // ------------------------------------------------------------------------------------------------------------

    AtmosphereCompositePass::AtmosphereCompositePass(AtmosphereSFERenderpass &atmosphere) : atmosphere_(atmosphere) {}

    void AtmosphereCompositePass::Declare(PassBuilder &b)
    {
        const ResourceHandle color = b.Read(atmosphere_.GetColorResource(), ResourceUsage::SampledTexture);
        b.WriteColor(b.Get("hdr"), 0);

        pipeline_ = RenderPipelineBuilder()
                            .Shader("Shaders/Atmosphere/AtmosphereComposite.shader")
                            .Depth(RhiRenderPipeline::Depth::None)
                            .CullMode(RHI::CullMode::None)
                            .FrontFace(RHI::FrontFace::CounterClockwise)
                            .Create(b.Targets());

        bindings_ = std::make_unique<GraphBindGroup>(*pipeline_, b.Graph());
        bindings_->SampledWith(1, color, SharedSamplers::GetLinearClampSampler(), RHI::ImageLayout::ShaderReadOnly);
    }

    void AtmosphereCompositePass::Execute(PassContext &ctx)
    {
        RHI::CommandList &cmd = ctx.Cmd();
        pipeline_->Bind(cmd);
        bindings_->Bind(cmd);
        cmd.Draw(3, 1, 0, 0);
    }
} // namespace SF::Engine
