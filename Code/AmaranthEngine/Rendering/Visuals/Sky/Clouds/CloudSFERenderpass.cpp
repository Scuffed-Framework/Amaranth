#include "CloudSFERenderpass.hpp"

#include <Gui/ImGui/ocornut/imgui.h>
#include <Rendering/Camera/Camera.hpp>
#include <Rendering/RHI/Pipelines/RenderPipelineBuilder.hpp>
#include <Rendering/SharedFunctions.hpp>
#include <Rendering/SharedSamplers.hpp>
#include <Rendering/Visuals/Sky/Atmosphere/LUT/AtmoLUTs.hpp>

namespace Amaranth
{
    bool CloudSFERenderpass::isWindowOpen = true;

    CloudSFERenderpass::CloudSFERenderpass(const std::shared_ptr<AtmosphereData> &data, std::string name) :
        name_(std::move(name)), data_(std::make_shared<AtmosphereData>(*data))
    {
        uiHandle = UIRegistry::Get().Register([this] { DrawImGuiPanel(); });

        atmoUBO_   = std::make_unique<UniformBuffer>(sizeof(AtmosphereFrameUBO));
        CloudData_ = std::make_unique<UniformBuffer>(sizeof(CloudData));

        cloudNoise_ = std::make_unique<CloudNoiseLUTs>(128, 128, 128); // baked (blocking) in its constructor

        isWindowOpen = true;
    }

    void CloudSFERenderpass::Declare(PassBuilder &b)
    {
        using U = ResourceUsage;
        using F = RHI::ImageFormat;

        // ---- inputs
        const ResourceHandle depth   = b.Read(b.Get("gbuf_depth"), U::SampledTexture);
        const ResourceHandle skyView = b.Read(b.Get("skyview_lut"), U::SampledTexture);
        const ResourceHandle apColor = b.Read(b.Get("aerial_color"), U::SampledTexture);
        const ResourceHandle apTrans = b.Read(b.Get("aerial_trans"), U::SampledTexture);
        const ResourceHandle apRange = b.Read(b.Get("aerial_range"), U::SampledTexture);

        // ---- quarter-res march targets (transient)
        const auto quarter = [&](const std::string &base, const F format)
        {
            GraphImageDesc d;
            d.format = format;
            d.scale  = 0.25f;
            return b.Create(b.NewImage(base + name_, d), U::StorageWrite);
        };
        cloudRender_                    = quarter("cloud_render_", F::RGBA16Float);
        const ResourceHandle cloudDepth = quarter("cloud_depth_", F::R32Float);
        const ResourceHandle cloudFog   = quarter("cloud_fog_", F::RGBA16Float);

        // ---- full-res composite (premultiplied cloud color; the blit pass draws it into "hdr")
        {
            GraphImageDesc d;
            d.format   = F::RGBA16Float;
            composite_ = b.Create(b.NewImage("cloud_composite_" + name_, d), U::StorageWrite);
        }

        // ---- temporal history: persistent ping-pong, initialized to "no cloud" (zero light, transmittance 1)
        const auto history = [&](const std::string &base, const int i, const F format)
        {
            GraphImageDesc d;
            d.format          = format;
            d.persistent      = true;
            d.clearOnAllocate = true;
            d.clearValue      = {0.0f, 0.0f, 0.0f, 1.0f};
            return b.Write(b.NewImage(base + std::to_string(i) + "_" + name_, d), U::StorageWrite);
        };
        ResourceHandle reconDepth[2], reconFog[2];
        for (int i = 0; i < 2; ++i)
        {
            reconColor_[i] = history("cloud_recon_color_", i, F::RGBA16Float);
            reconDepth[i]  = history("cloud_recon_depth_", i, F::R32Float);
            reconFog[i]    = history("cloud_recon_fog_", i, F::RGBA16Float);
        }

        // ---- pipelines
        raymarchPipeline_    = std::make_unique<ComputePipeline>("Shaders/Clouds/RaymarchClouds.shader"_asset);
        reconstructPipeline_ = std::make_unique<ComputePipeline>("Shaders/Clouds/Reconstruct.shader"_asset);
        compositePipeline_   = std::make_unique<ComputePipeline>("Shaders/Clouds/Composite.shader"_asset);

        // ---- bindings. Images this pass writes are in General for the whole pass (sampled reads of them use the
        // General layout); inputs from earlier passes are ShaderReadOnly. Bindings a shader no longer declares are
        // skipped by GraphBindGroup.
        constexpr auto kGeneral = RHI::ImageLayout::General;
        const FrameGraph &graph = b.Graph();

        const RHI::BindGroupEntry cloudUbo = CloudData_->GetBindEntry(21);
        const RHI::BindGroupEntry atmoUbo  = atmoUBO_->GetBindEntry(29);
        const RHI::BindGroupEntry camera   = GetSharedCameraBuffer().GetBindEntry(31);

        AtmoLUTs &luts = AtmoLUTs::Get();
        const auto *ap = luts.GetAerialPerspectiveLUT();

        RHI::BindGroupEntry multiScatter =
                luts.GetMultiScatterLUT()->GetTexture()->GetBindEntry(27, RHI::DescriptorType::CombinedImageSampler);
        multiScatter.sampler = SharedSamplers::GetLinearClampSampler();

        // Raymarch
        raymarchSet_ = std::make_unique<GraphBindGroup>(*raymarchPipeline_, graph);
        raymarchSet_->Entry(cloudUbo)
                .Entry(atmoUbo)
                .Entry(camera)
                .Storage(2, cloudRender_)
                .Storage(14, cloudDepth)
                .Storage(22, cloudFog)
                .Sampled(4, depth) // clip against scene depth (geometry inside / in front of the layer)
                .Entry(cloudNoise_->GetBaseTexture()->GetBindEntry(6, RHI::DescriptorType::SampledImage))
                .Entry(cloudNoise_->GetDetailTexture()->GetBindEntry(7, RHI::DescriptorType::SampledImage))
                .Entry(cloudNoise_->GetWeatherTexture()->GetBindEntry(8, RHI::DescriptorType::SampledImage))
                .Entry(cloudNoise_->GetCurlTexture()->GetBindEntry(9, RHI::DescriptorType::SampledImage))
                // Atmosphere LUTs: without these inTransmittanceLut/inSkyViewLut/inMultiScatterLUT are unbound and
                // all cloud lighting is zero.
                .Entry(luts.GetTransmittanceLUT()->GetTexture()->GetBindEntry(10, RHI::DescriptorType::SampledImage))
                .SampledWith(20, skyView, SharedSamplers::GetLinearClampSampler())
                .Entry(multiScatter)
                // Aerial perspective froxel volume + range: the same three resources Atmosphere.shader samples for
                // geometry, baked earlier this frame by the atmosphere pass. Own samplers, as the atmosphere does.
                .SampledWith(30, apColor, ap->GetAerialPerspectiveColorRGBTransR()->GetSampler())
                .SampledWith(32, apTrans, ap->GetAerialPerspectiveTransGB()->GetSampler())
                .SampledWith(33, apRange, ap->GetAerialPerspectiveRange()->GetSampler());

        for (int p = 0; p < 2; ++p)
        {
            const int hist = 1 - p;

            // Reconstruct: slot p writes recon[p] and reads recon[hist] as history.
            reconstructSet_[p] = std::make_unique<GraphBindGroup>(*reconstructPipeline_, graph);
            reconstructSet_[p]
                    ->Entry(cloudUbo)
                    .Entry(atmoUbo)
                    .Entry(camera)
                    .Sampled(3, cloudRender_, kGeneral)
                    .Sampled(15, cloudDepth, kGeneral)
                    .Sampled(23, cloudFog, kGeneral)
                    .Storage(12, reconColor_[p])
                    .Storage(16, reconDepth[p])
                    .Storage(24, reconFog[p])
                    .Sampled(18, reconColor_[hist], kGeneral)
                    .Sampled(19, reconDepth[hist], kGeneral)
                    .Sampled(26, reconFog[hist], kGeneral);

            // Composite: reads this frame's reconstruction, writes the premultiplied composite.
            compositeSet_[p] = std::make_unique<GraphBindGroup>(*compositePipeline_, graph);
            compositeSet_[p]
                    ->Storage(0, composite_)
                    .Sampled(13, reconColor_[p], kGeneral)
                    .Sampled(17, reconDepth[p], kGeneral) // cloud hit depth, for occluding geometry
                    .Sampled(25, reconFog[p], kGeneral)
                    .Sampled(4, depth);
        }
    }

    void CloudSFERenderpass::SetFrameData(const Mat4 &invProj, const Mat4 &invView, const Vec3 &cameraPos,
                                          const Vec3 &planetPos, const Vec3 &sunDir, const Vec2 screenSize) const
    {
        const Vec3 sd = length(sunDir) > 1e-6f ? normalize(sunDir) : Vec3(0.577f, 0.577f, 0.577f);

        const float ruToM = data_->params.bottomRadius / data_->params.renderUnitRadius;
        const Vec3 pos    = (cameraPos - planetPos) * ruToM;

        data_->ubo.invProj          = invProj;
        data_->ubo.invView          = invView;
        data_->ubo.cameraPos        = Vec4(pos, 0.0f);
        data_->ubo.planetPos        = Vec4(0.0f);
        data_->ubo.sunDir           = Vec4(sd, data_->params.sunIntensity);
        data_->ubo.bottomRadius     = data_->params.bottomRadius;
        data_->ubo.topRadius        = data_->params.topRadius;
        data_->ubo.renderUnitRadius = data_->params.renderUnitRadius;
        data_->ubo.screenSize       = screenSize;
        data_->ubo.sunCol           = Vec4(1);
    }

    void CloudSFERenderpass::Execute(PassContext &ctx)
    {
        drawThisFrame_ = false;
        if (!enabled)
            return;

        const uint32_t cur         = parity_;
        const GraphImage quarter   = ctx.Get(cloudRender_);
        const GraphImage recon     = ctx.Get(reconColor_[cur]);
        const GraphImage composite = ctx.Get(composite_);
        if (!quarter || !recon || !composite)
            return;

        totalTime_ += 0.016f;
        atmoUBO_->Update(data_->ubo);
        UpdateCloudData();

        RHI::CommandList &cmd = ctx.Cmd();

        const auto dispatch = [&](ComputePipeline &pipeline, GraphBindGroup &set, const GraphImage &extent)
        {
            pipeline.Bind(cmd);
            set.Bind(cmd);
            SharedSamplers::Bind(cmd, 1); // against this pipeline's layout: it does not carry over between stages
            pipeline.Dispatch(cmd, UVec3{extent.width, extent.height, 1u},
                              {/*LOCAL_X=*/8, /*LOCAL_Y=*/8, /*LOCAL_Z=*/1});
            ctx.StorageBarrier(); // the next stage reads what this one wrote
        };

        dispatch(*raymarchPipeline_, *raymarchSet_, quarter);
        dispatch(*reconstructPipeline_, *reconstructSet_[cur], recon);
        dispatch(*compositePipeline_, *compositeSet_[cur], composite);

        drawThisFrame_ = true;
        parity_ ^= 1u;
    }

    void CloudSFERenderpass::UpdateCloudData()
    {
        CloudData ubo{};

        ubo.cloudBottomRadius = data_->params.bottomRadius + minAlt;
        ubo.cloudTopRadius    = data_->params.bottomRadius + maxAlt;
        ubo.stepCount         = static_cast<float>(marchSteps);
        ubo.lightStepCount    = static_cast<float>(lightMarchSteps);

        ubo.cloudDensityScale   = densityScale;
        ubo.cloudCoverage       = coverage;
        ubo.cloudDetailScale    = cloudDetailScale;
        ubo.cloudCurlNoiseScale = cloudCurlNoiseScale;
        ubo.cloudBaseNoiseScale = cloudBaseNoiseScale;
        ubo.cloudWeatherUVScale = cloudWeatherUVScale;
        ubo.precipitationBias   = precipitationBias;
        ubo.FadeDistance2d      = FadeDistance2d;
        ubo.fadeSmoothDist      = fadeSmoothDist;

        ubo.time   = totalTime_;
        ubo.Wind   = Wind;
        ubo.Speed  = Speed;
        ubo.unused = unused;

        ubo.msAttenuation      = msAttenuation;
        ubo.msContribution     = msContribution;
        ubo.msPhaseAttenuation = msPhaseAttenuation;
        ubo.msOctaves          = static_cast<float>(msOctaves);

        ubo.transitionStartAltitude = transitionStartAltitude;
        ubo.transitionEndAltitude   = transitionEndAltitude;
        ubo.twoDColumnSamples       = static_cast<float>(twoDColumnSamples);

        frameCounter_  = (frameCounter_ + 1) % 256;
        ubo.frameIndex = static_cast<int>(frameCounter_);

        CloudData_->Update(ubo);
    }

    // ------------------------------------------------------------------------------------------------------------
    // Blit
    // ------------------------------------------------------------------------------------------------------------

    CloudBlitPass::CloudBlitPass(CloudSFERenderpass &clouds) : clouds_(clouds) {}

    void CloudBlitPass::Declare(PassBuilder &b)
    {
        const ResourceHandle composite = b.Read(clouds_.GetCompositeResource(), ResourceUsage::SampledTexture);
        b.WriteColor(b.Get("hdr"), 0);

        pipeline_ = RenderPipelineBuilder()
                            .Shader("Shaders/Clouds/CloudBlit.shader")
                            .Depth(RhiRenderPipeline::Depth::None)
                            .CullMode(RHI::CullMode::None)
                            .FrontFace(RHI::FrontFace::CounterClockwise)
                            .Create(b.Targets());

        bindings_ = std::make_unique<GraphBindGroup>(*pipeline_, b.Graph());
        bindings_->SampledWith(1, composite, SharedSamplers::GetLinearClampSampler(), RHI::ImageLayout::ShaderReadOnly);
    }

    void CloudBlitPass::Execute(PassContext &ctx)
    {
        if (!clouds_.DrawThisFrame())
            return;

        RHI::CommandList &cmd = ctx.Cmd();
        pipeline_->Bind(cmd);
        bindings_->Bind(cmd);
        cmd.Draw(3, 1, 0, 0);
    }

    void CloudSFERenderpass::DrawImGuiPanel()
    {
        if (!isWindowOpen)
            return;

        ImGui::Begin("Cloud Debug", &isWindowOpen);
        ImGui::Checkbox("Enabled", &enabled);
        ImGui::SliderFloat("Min Altitude", &minAlt, 1000.0f, 50000.0f);
        ImGui::SliderFloat("Max Altitude", &maxAlt, 1000.0f, 50000.0f);
        ImGui::SliderFloat("Density Scale", &densityScale, 0.0f, 10.0f);
        ImGui::SliderFloat("Coverage", &coverage, 0.0f, 1.0f);
        ImGui::SliderInt("March Steps", &marchSteps, 4, 128);
        ImGui::SliderInt("Light March Steps", &lightMarchSteps, 2, 32);
        ImGui::SliderFloat("Base Noise Scale", &cloudBaseNoiseScale, 0.1f, 10.0f);
        ImGui::SliderFloat("Detail Scale", &cloudDetailScale, 0.1f, 10.0f);
        ImGui::SliderFloat("Curl Strength", &cloudCurlNoiseScale, 0.0f, 5.0f);
        ImGui::SliderFloat("Weather UV Scale", &cloudWeatherUVScale, 0.1f, 10.0f);
        ImGui::Separator();
        ImGui::TextUnformatted("Multiple scattering (Oz octaves)");
        ImGui::SliderInt("MS Octaves", &msOctaves, 1, 8);
        ImGui::SliderFloat("MS Attenuation (a)", &msAttenuation, 0.01f, 1.0f);
        ImGui::SliderFloat("MS Contribution (b)", &msContribution, 0.0f, 1.0f);
        ImGui::SliderFloat("MS Phase Atten (c)", &msPhaseAttenuation, 0.0f, 1.0f);
        ImGui::Separator();
        ImGui::TextUnformatted("Real <-> fake (2D) cloud distance fade (m from camera)");
        ImGui::SliderFloat("Fade Start", &FadeDistance2d, 1000.0f, 100000.0f);
        ImGui::SliderFloat("Fade Width", &fadeSmoothDist, 500.0f, 100000.0f);
        ImGui::Separator();
        ImGui::TextUnformatted("2D <-> volumetric transition (altitude, m)");
        ImGui::SliderFloat("Transition Start", &transitionStartAltitude, 1000.0f, 100000.0f);
        ImGui::SliderFloat("Transition End", &transitionEndAltitude, 2000.0f, 200000.0f);
        ImGui::SliderInt("2D Column Samples", &twoDColumnSamples, 2, 16);
        ImGui::End();
    }
} // namespace Amaranth
