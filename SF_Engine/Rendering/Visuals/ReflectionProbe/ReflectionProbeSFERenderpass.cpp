#include "ReflectionProbeSFERenderpass.hpp"

#include <algorithm>

#include <Rendering/SharedSamplers.hpp>

namespace SF::Engine
{
    namespace
    {
        // Mirrors ProbeParams in Shaders/ReflectionProbe/ProbeSky.shader (std140: two float4 rows, then
        // four scalar ints -- deliberately NOT an int3, which would be 16-byte aligned and grow the struct).
        struct ProbeParamsGpu
        {
            Vec4 skyColor;    // rgb = analytic sky colour, a = intensity
            Vec4 groundColor; // rgb = analytic ground colour
            int32_t useAtmosphere;
            int32_t pad0;
            int32_t pad1;
            int32_t pad2;
        };
        static_assert(sizeof(ProbeParamsGpu) == 48, "ProbeParamsGpu must match ProbeParams in ProbeSky.shader");
    } // namespace

    ReflectionProbeSFERenderpass::ReflectionProbeSFERenderpass()
    {
        atmoUbo_   = std::make_unique<UniformBuffer>(sizeof(AtmosphereFrameUBO));
        paramsUbo_ = std::make_unique<UniformBuffer>(sizeof(ProbeParamsGpu));
    }

    void ReflectionProbeSFERenderpass::Declare(PassBuilder &b)
    {
        // The SkyView LUT is baked by the atmosphere pass; reading it here orders this pass after that one.
        const ResourceHandle skyView = b.Read(b.Get("skyview_lut"), ResourceUsage::SampledTexture);

        // A cube with a fixed face size, kept across frames. Mip 0 = raw radiance, mips 1.. = GGX prefiltered.
        GraphImageDesc desc;
        desc.format       = RHI::ImageFormat::RGBA16Float;
        desc.viewRelative = false;
        desc.size         = {kFaceSize, kFaceSize};
        desc.mipLevels    = kMipCount;
        desc.cube         = true;
        desc.persistent   = true;
        cube_             = b.Write(b.NewImage("reflection_probe", desc), ResourceUsage::StorageWrite);

        skyPipeline_       = std::make_unique<ComputePipeline>("Shaders/ReflectionProbe/ProbeSky.shader"_asset);
        prefilterPipeline_ = std::make_unique<ComputePipeline>("Shaders/ReflectionProbe/ProbePrefilter.shader"_asset);

        const FrameGraph &graph = b.Graph();

        // Sky pass: atmo UBO, params UBO, SkyView LUT, mip-0 storage view.
        skySet_ = std::make_unique<GraphBindGroup>(*skyPipeline_, graph);
        skySet_->Entry(atmoUbo_->GetBindEntry(0))
                .Entry(paramsUbo_->GetBindEntry(1))
                .SampledWith(2, skyView, SharedSamplers::GetLinearClampSampler(), RHI::ImageLayout::ShaderReadOnly)
                .StorageMip(3, cube_, 0);

        // Prefilter passes: sample mip 0 (as a cube), write mip m. The cube is in General while this pass runs.
        for (uint32_t m = 1; m < kMipCount; ++m)
        {
            auto set = std::make_unique<GraphBindGroup>(*prefilterPipeline_, graph);
            set->SampledMip(0, cube_, 0, RHI::ImageLayout::General).StorageMip(1, cube_, m);
            prefilterSets_.push_back(std::move(set));
        }
    }

    void ReflectionProbeSFERenderpass::Execute(PassContext &ctx)
    {
        ++frameCounter_;
        if (captured_ && (frameCounter_ % updateInterval_) != 0)
            return;

        const GraphImage cube = ctx.Get(cube_);
        if (!cube)
            return;
        const uint32_t levels = std::min(cube.mipLevels, kMipCount);
        if (levels < 2)
            return;

        ProbeParamsGpu params{};
        params.skyColor      = Vec4(analyticSky_, analyticIntensity_);
        params.groundColor   = Vec4(analyticGround_, 0.0f);
        params.useAtmosphere = atmosphere_ ? 1 : 0;
        paramsUbo_->Update(params);

        AtmosphereFrameUBO atmo{};
        if (atmosphere_)
            atmo = atmosphere_->GetFrameData();
        atmoUbo_->Update(atmo);

        RHI::CommandList &cmd = ctx.Cmd();

        // 1) Sky -> mip 0.
        skyPipeline_->Bind(cmd);
        skySet_->Bind(cmd);
        skyPipeline_->Dispatch(cmd, UVec3{kFaceSize, kFaceSize, 6}, {8, 8, 1});

        // Mip 0 must be visible to the prefilter's sampled reads.
        ctx.StorageBarrier();

        // 2) GGX prefilter: one dispatch per mip, each reading mip 0 only (so no dependency between them).
        prefilterPipeline_->Bind(cmd);
        SharedSamplers::Bind(cmd, 1);
        for (uint32_t m = 1; m < levels; ++m)
        {
            prefilterSets_[m - 1]->Bind(cmd);
            const uint32_t size = std::max(1u, kFaceSize >> m);
            prefilterPipeline_->Dispatch(cmd, UVec3{size, size, 6}, {8, 8, 1});
        }

        captured_ = true;
    }
} // namespace SF::Engine
