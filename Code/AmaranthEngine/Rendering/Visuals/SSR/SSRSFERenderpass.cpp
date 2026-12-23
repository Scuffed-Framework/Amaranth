#include "SSRSFERenderpass.hpp"

#include <string>

#include <Gui/ImGui/ocornut/imgui.h>
#include <Rendering/Camera/Camera.hpp>
#include <Rendering/RHI/Pipelines/RenderPipelineBuilder.hpp>
#include <Rendering/SharedFunctions.hpp>
#include <Rendering/SharedSamplers.hpp>

namespace Amaranth
{
    bool SSRSFERenderpass::isWindowOpen = true;

    SSRSFERenderpass::SSRSFERenderpass()
    {
        uiHandle_    = UIRegistry::Get().Register([this] { DrawImGuiPanel(); });
        ssrUBO_      = std::make_unique<UniformBuffer>(sizeof(SSRParams));
        isWindowOpen = true;
    }

    void SSRSFERenderpass::Declare(PassBuilder &b)
    {
        using U = ResourceUsage;

        // ---- inputs
        const ResourceHandle depth  = b.Read(b.Get("gbuf_depth"), U::SampledTexture);
        const ResourceHandle normal = b.Read(b.Get("gbuf_normal"), U::SampledTexture);
        const ResourceHandle pbr    = b.Read(b.Get("gbuf_pbr"), U::SampledTexture);
        hdr_                        = b.Read(b.Get("hdr"), U::SampledTexture);
        const ResourceHandle hiz    = b.Read(b.Get("hiz_pyramid"), U::SampledTexture);
        const ResourceHandle probe  = b.Read(b.Get("reflection_probe"), U::SampledTexture);

        // ---- intra-frame scratch (transient: allocated only while this pass and the composite are alive)
        const auto scratch = [&b](const char *name)
        {
            GraphImageDesc d;
            d.format = RHI::ImageFormat::RGBA16Float;
            return b.Create(b.NewImage(name, d), U::StorageWrite);
        };
        const ResourceHandle rayDir     = scratch("ssr_ray_dir");     // rgb=dir WS, a=NdotH
        const ResourceHandle rayData    = scratch("ssr_ray_data");    // r=roughnessA g=metallic b=skyMask a=pdf
        const ResourceHandle traceColor = scratch("ssr_trace_color"); // rgb=radiance, a=confidence
        const ResourceHandle traceHit   = scratch("ssr_trace_hit");   // r=hitMask g=hitT b=pdf
        const ResourceHandle filtered   = scratch("ssr_filtered");    // rgb=denoised, a=confidence

        // ---- history: persistent ping-pong, zeroed whenever (re)allocated
        ResourceHandle accumColor[2];   // rgb + a=confidence
        ResourceHandle accumMoments[2]; // r=mean g=mean2 b=historyCount a=hitMask
        for (int i = 0; i < 2; ++i)
        {
            GraphImageDesc h;
            h.format          = RHI::ImageFormat::RGBA16Float;
            h.persistent      = true;
            h.clearOnAllocate = true;
            accumColor[i]     = b.Write(b.NewImage("ssr_accum_color_" + std::to_string(i), h), U::StorageWrite);
            accumMoments[i]   = b.Write(b.NewImage("ssr_accum_moments_" + std::to_string(i), h), U::StorageWrite);
        }

        // ---- pipelines
        rayGenPipeline_   = std::make_unique<ComputePipeline>("Shaders/SSR/RayGen.shader"_asset);
        tracePipeline_    = std::make_unique<ComputePipeline>("Shaders/SSR/Trace.shader"_asset);
        temporalPipeline_ = std::make_unique<ComputePipeline>("Shaders/SSR/TemporalAccumulate.shader"_asset);
        spatialPipeline_  = std::make_unique<ComputePipeline>("Shaders/SSR/SpatialFilter.shader"_asset);

        // ---- bindings. Images this pass writes are in General for the whole pass, so reading one of them as a
        // sampled image uses the General layout; images produced by earlier passes are ShaderReadOnly.
        const RHI::BindGroupEntry ubo    = ssrUBO_->GetBindEntry(0);
        const RHI::BindGroupEntry camera = GetSharedCameraBuffer().GetBindEntry(kSSRCameraBind);
        constexpr auto kGeneral          = RHI::ImageLayout::General;
        const FrameGraph &graph          = b.Graph();

        rayGenSet_ = std::make_unique<GraphBindGroup>(*rayGenPipeline_, graph);
        rayGenSet_->Entry(ubo)
                .Entry(camera)
                .Sampled(1, depth)
                .Sampled(2, normal)
                .Sampled(3, pbr)
                .Storage(4, rayDir)
                .Storage(5, rayData);

        // 1 = depth, 2 = world normal (back-face hit rejection), 3 = hdr, 10 = Hi-Z pyramid, 11 = probe cube.
        // NOT 8/9: those numbers are taken by the shared samplers, see the note in Trace.shader.
        traceSet_ = std::make_unique<GraphBindGroup>(*tracePipeline_, graph);
        traceSet_->Entry(ubo)
                .Entry(camera)
                .Sampled(1, depth)
                .Sampled(2, normal)
                .Sampled(3, hdr_)
                .Sampled(4, rayDir, kGeneral)
                .Sampled(5, rayData, kGeneral)
                .Storage(6, traceColor)
                .Storage(7, traceHit)
                .Sampled(10, hiz)
                .Sampled(11, probe);

        for (int p = 0; p < 2; ++p)
        {
            const int hist = 1 - p;

            temporalSet_[p] = std::make_unique<GraphBindGroup>(*temporalPipeline_, graph);
            temporalSet_[p]
                    ->Entry(ubo)
                    .Entry(camera)
                    .Sampled(1, depth)
                    .Sampled(3, traceColor, kGeneral)
                    .Sampled(4, traceHit, kGeneral)
                    .Sampled(5, accumColor[hist], kGeneral)
                    .Sampled(6, accumMoments[hist], kGeneral)
                    .Storage(7, accumColor[p])
                    .Storage(8, accumMoments[p]);

            spatialSet_[p] = std::make_unique<GraphBindGroup>(*spatialPipeline_, graph);
            spatialSet_[p]
                    ->Entry(ubo)
                    .Entry(camera)
                    .Sampled(1, depth)
                    .Sampled(2, normal)
                    .Sampled(3, pbr)
                    .Sampled(4, accumColor[p], kGeneral)
                    .Sampled(5, accumMoments[p], kGeneral)
                    .Storage(6, filtered);
        }
    }

    void SSRSFERenderpass::UpdateUBO(UVec2 resolution)
    {
        SSRParams p{};
        // The dispatch/image resolution actually in use ("hdr"'s extent): every shader derives uv, Hi-Z level sizes
        // and texel coords from this, so it must agree exactly with the images being traced.
        p.screenSize    = Vec2(static_cast<float>(resolution.x), static_cast<float>(resolution.y));
        p.invScreenSize = Vec2(1.0f / p.screenSize.x, 1.0f / p.screenSize.y);

        p.maxSteps    = maxSteps;
        p.thickness   = thickness;
        p.strideScale = strideScale;
        frameCounter_ = (frameCounter_ + 1) % 65536u;
        p.frameIndex  = static_cast<int32_t>(frameCounter_);

        p.maxRoughness     = maxRoughness;
        p.intensity        = intensity;
        p.temporalBlendMin = temporalBlendMin;
        p.temporalBlendMax = temporalBlendMax;

        p.spatialRadiusPx    = spatialRadiusPx;
        p.varianceClampGamma = varianceClampGamma;
        p.debugView          = static_cast<int32_t>(debugView);
        p.binarySearchSteps  = binarySearchSteps;

        p.ambientSkyColor    = ambientSkyColor;
        p.ambientIntensity   = ambientIntensity;
        p.ambientGroundColor = ambientGroundColor;
        p.edgeFadeStart      = edgeFadeStart;

        p.bTemporalEnabled         = temporalEnabled ? 1 : 0;
        p.bSpatialEnabled          = spatialEnabled ? 1 : 0;
        p.bProbeFallbackEnabled    = probeFallbackEnabled ? 1 : 0;
        p.depthBufferThicknessBias = depthBufferThicknessBias;

        ssrUBO_->Update(p);
    }

    void SSRSFERenderpass::Execute(PassContext &ctx)
    {
        if (!enabled)
            return;

        const GraphImage hdr = ctx.Get(hdr_);
        if (!hdr)
            return;

        const UVec2 resolution{hdr.width, hdr.height};
        const UVec3 full{resolution.x, resolution.y, 1};
        UpdateUBO(resolution);

        const uint32_t cur = parity_;
        parity_ ^= 1u;

        RHI::CommandList &cmd = ctx.Cmd();

        const auto dispatch = [&](ComputePipeline &pipeline, GraphBindGroup &set)
        {
            pipeline.Bind(cmd);
            set.Bind(cmd);
            // Set 1 must be bound against this pipeline's layout: BindGroup() uses the layout of whatever is bound,
            // and each SSR stage has its own set-0 layout, so a set-1 binding does not carry over between stages.
            SharedSamplers::Bind(cmd, 1);
            pipeline.Dispatch(cmd, full, {8, 8, 1});
            ctx.StorageBarrier(); // the next stage reads what this one wrote
        };

        dispatch(*rayGenPipeline_, *rayGenSet_);
        dispatch(*tracePipeline_, *traceSet_);
        dispatch(*temporalPipeline_, *temporalSet_[cur]);
        dispatch(*spatialPipeline_, *spatialSet_[cur]);
    }

    // ------------------------------------------------------------------------------------------------------------
    // Composite
    // ------------------------------------------------------------------------------------------------------------

    SSRCompositePass::SSRCompositePass(SSRSFERenderpass &ssr) : ssr_(ssr) {}

    void SSRCompositePass::Declare(PassBuilder &b)
    {
        using U = ResourceUsage;

        const ResourceHandle depth      = b.Read(b.Get("gbuf_depth"), U::SampledTexture);
        const ResourceHandle normal     = b.Read(b.Get("gbuf_normal"), U::SampledTexture);
        const ResourceHandle albedo     = b.Read(b.Get("gbuf_albedo"), U::SampledTexture);
        const ResourceHandle pbr        = b.Read(b.Get("gbuf_pbr"), U::SampledTexture);
        const ResourceHandle filtered   = b.Read(b.Get("ssr_filtered"), U::SampledTexture);
        const ResourceHandle rayDir     = b.Read(b.Get("ssr_ray_dir"), U::SampledTexture);
        const ResourceHandle traceColor = b.Read(b.Get("ssr_trace_color"), U::SampledTexture);
        const ResourceHandle traceHit   = b.Read(b.Get("ssr_trace_hit"), U::SampledTexture);
        const ResourceHandle hiz        = b.Read(b.Get("hiz_pyramid"), U::SampledTexture); // debug viewer only
        b.WriteColor(b.Get("hdr"), 0);

        // Fullscreen triangle blended into "hdr"
        pipeline_ = RenderPipelineBuilder()
                            .Shader("Shaders/SSR/Composite.shader")
                            .Depth(RhiRenderPipeline::Depth::None)
                            .CullMode(RHI::CullMode::None)
                            .FrontFace(RHI::FrontFace::CounterClockwise)
                            .Create(b.Targets());

        bindings_ = std::make_unique<GraphBindGroup>(*pipeline_, b.Graph());
        bindings_->Entry(ssr_.GetParamsBuffer().GetBindEntry(0))
                .Entry(GetSharedCameraBuffer().GetBindEntry(kSSRCameraBind))
                .Sampled(1, depth)
                .Sampled(2, normal)
                .Sampled(3, albedo)
                .Sampled(4, pbr)
                .Sampled(5, filtered)
                .Sampled(6, rayDir)
                .Sampled(7, traceColor)
                .Sampled(8, traceHit)
                .Sampled(9, hiz);
    }

    void SSRCompositePass::Execute(PassContext &ctx)
    {
        if (!ssr_.enabled)
            return;

        RHI::CommandList &cmd = ctx.Cmd();
        pipeline_->Bind(cmd);
        bindings_->Bind(cmd);
        SharedSamplers::Bind(cmd, 1);
        cmd.Draw(3, 1, 0, 0);
    }

    void SSRSFERenderpass::DrawImGuiPanel()
    {
        if (!isWindowOpen)
            return;

        ImGui::Begin("SSR Debug", &isWindowOpen);
        ImGui::Checkbox("Enabled", &enabled);
        ImGui::Checkbox("Temporal Accumulation", &temporalEnabled);
        ImGui::Checkbox("Spatial Filter", &spatialEnabled);
        ImGui::Checkbox("Probe Fallback (environment probe on miss)", &probeFallbackEnabled);
        ImGui::Separator();
        ImGui::SliderInt("Max Hi-Z Iterations", &maxSteps, 8, 256);
        ImGui::SliderFloat("Hit Thickness (world units)", &thickness, 0.005f, 2.0f);
        ImGui::TextDisabled("Stride Scale: unused by Hi-Z trace");
        ImGui::SliderFloat("Stride Scale", &strideScale, 0.1f, 4.0f);
        ImGui::SliderInt("Hi-Z Debug Level (0 = depth)", &binarySearchSteps, 0, 12);
        ImGui::SliderFloat("Max Roughness", &maxRoughness, 0.0f, 1.0f);
        ImGui::SliderFloat("Intensity", &intensity, 0.0f, 4.0f);
        ImGui::Separator();
        ImGui::SliderFloat("Temporal Blend Min", &temporalBlendMin, 0.0f, 1.0f);
        ImGui::SliderFloat("Temporal Blend Max", &temporalBlendMax, 0.0f, 1.0f);
        ImGui::SliderFloat("Spatial Radius (px)", &spatialRadiusPx, 0.0f, 32.0f);
        ImGui::SliderFloat("Variance Clamp Gamma", &varianceClampGamma, 0.0f, 16.0f);
        ImGui::Separator();
        ImGui::ColorEdit3("Ambient Sky Color", &ambientSkyColor.x);
        ImGui::ColorEdit3("Ambient Ground Color", &ambientGroundColor.x);
        ImGui::SliderFloat("Ambient Intensity", &ambientIntensity, 0.0f, 4.0f);
        ImGui::Separator();
        const char *debugNames[] = {"None",       "Ray Direction",  "Trace Raw", "Temporal", "Spatial (Final)",
                                    "Confidence", "Trace Hit Mask", "Hi-Z Level"};
        int dbgIdx               = static_cast<int>(debugView);
        if (ImGui::Combo("Debug View", &dbgIdx, debugNames, IM_ARRAYSIZE(debugNames)))
            debugView = static_cast<SSRDebugView>(dbgIdx);
        ImGui::End();
    }
} // namespace Amaranth
