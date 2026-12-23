#include "OceanSFERenderpass.hpp"

#include <chrono>
#include <string>

#include <Engine/Engine.hpp>
#include <Platform/Windowing/WindowManager.hpp>
#include <Rendering/Camera/CameraController.hpp>
#include <Rendering/RHI/Pipelines/RenderPipelineBuilder.hpp>
#include <Rendering/SharedSamplers.hpp>
#include <Rendering/Visuals/Mesh/Vertex.hpp>

namespace Amaranth
{
    OceanTessellationSFERenderpass::OceanTessellationSFERenderpass(const OceanTessellationParams &params) :
        params_(params)
    {
        clipmapMesh_ = std::make_unique<OceanClipmapMesh>(
                /*ringCount=*/5,
                /*baseExtent=*/200.0f,
                /*patchCount=*/params_.patchCount);

        ubo_         = std::make_unique<UniformBuffer>(sizeof(OceanTessellationFrameUBO));
        spectrumUBO_ = std::make_unique<UniformBuffer>(sizeof(OceanFFTSpectrumUBO));

        spectrumParamsBuf_ = std::make_unique<Buffer>(sizeof(SpectrumParameters) * fftSettings_.spectrums.size(),
                                                      RHI::BufferUsageFlags::Storage, RHI::MemoryUsage::DeviceLocal,
                                                      std::as_bytes(std::span(fftSettings_.spectrums)));

        // All six kernels live in one shader file and are selected with a define.
        const auto kernel = [](const char *kernelName)
        {
            return std::make_unique<ComputePipeline>("Shaders/Ocean/OceanFFTSpectrum.shader"_asset,
                                                     std::vector<Shader::Define>{{"OCEAN_FFT_KERNEL", kernelName}});
        };
        initSpectrumPipeline_   = kernel("CS_InitializeSpectrum");
        packConjugatePipeline_  = kernel("CS_PackSpectrumConjugate");
        updateSpectrumPipeline_ = kernel("CS_UpdateSpectrumForFFT");
        horizontalFFTPipeline_  = kernel("CS_HorizontalFFT");
        verticalFFTPipeline_    = kernel("CS_VerticalFFT");
        assemblePipeline_       = kernel("CS_AssembleMaps");

        SyncParamsToFrameData();
    }

    void OceanTessellationSFERenderpass::Declare(PassBuilder &b)
    {
        using U = ResourceUsage;

        const uint32_t N = fftSettings_.N;

        const auto layered = [&](const char *name, const uint32_t layers, const bool persistent, const bool zeroed)
        {
            GraphImageDesc d;
            d.format          = RHI::ImageFormat::RGBA32Float;
            d.viewRelative    = false;
            d.size            = {N, N};
            d.arrayLayers     = layers;
            d.persistent      = persistent;
            d.clearOnAllocate = zeroed;
            return b.NewImage(name, d);
        };

        const ResourceHandle initial = b.Write(layered("ocean_initial_spectrum", 4, true, false), U::StorageWrite);
        const ResourceHandle fourier = b.Create(layered("ocean_fourier", 8, false, false), U::StorageWrite);
        displacement_                = b.Write(layered("ocean_displacement", 4, true, true), U::StorageWrite);
        slope_                       = b.Write(layered("ocean_slope", 4, true, true), U::StorageWrite);

        RHI::BindGroupEntry params;
        params.binding = 1;
        params.type    = RHI::DescriptorType::StorageBuffer;
        params.buffer  = spectrumParamsBuf_->GetBuffer();
        params.range   = ~0ull;

        const FrameGraph &graph = b.Graph();
        const auto makeSet      = [&](ComputePipeline &pipeline)
        {
            // Superset of every kernel's bindings; whatever a kernel doesn't declare is skipped.
            auto set = std::make_unique<GraphBindGroup>(pipeline, graph);
            set->Entry(spectrumUBO_->GetBindEntry(0))
                    .Entry(params)
                    .Storage(2, initial)
                    .Storage(3, fourier)
                    .Storage(4, displacement_)
                    .Storage(5, slope_)
                    .Storage(6, fourier);
            return set;
        };

        initSpectrumSet_   = makeSet(*initSpectrumPipeline_);
        packConjugateSet_  = makeSet(*packConjugatePipeline_);
        updateSpectrumSet_ = makeSet(*updateSpectrumPipeline_);
        horizontalFFTSet_  = makeSet(*horizontalFFTPipeline_);
        verticalFFTSet_    = makeSet(*verticalFFTPipeline_);
        assembleSet_       = makeSet(*assemblePipeline_);
    }

    void OceanTessellationSFERenderpass::Execute(PassContext &ctx)
    {
        if (!ctx.Get(displacement_) || !ctx.Get(slope_))
            return; // allocation failed (already logged by the graph)

        UpdateFrameData();
        UpdateUBO();
        RunFFT(ctx);
    }

    void OceanTessellationSFERenderpass::RunFFT(PassContext &ctx)
    {
        RHI::CommandList &cmd = ctx.Cmd();
        const uint32_t N      = fftSettings_.N;
        const uint32_t g      = N / 8; // 8x8 workgroups over the N x N field

        // One kernel: bind, dispatch, make its output visible to the next kernel (everything here is storage).
        const auto run = [&](ComputePipeline &pipeline, GraphBindGroup &set, const uint32_t x, const uint32_t y)
        {
            pipeline.Bind(cmd);
            set.Bind(cmd);
            cmd.Dispatch(x, y, 1);
            ctx.StorageBarrier();
        };

        // 0. One-time: initial spectrum. CS_PackSpectrumConjugate reads the image it writes (the mirrored
        //    coordinate), hence a barrier between the two even though both are "init".
        if (needsInit_)
        {
            run(*initSpectrumPipeline_, *initSpectrumSet_, g, g);
            run(*packConjugatePipeline_, *packConjugateSet_, g, g);
            needsInit_ = false;
        }

        // 1. Time-evolve the spectrum into the Fourier working set.
        run(*updateSpectrumPipeline_, *updateSpectrumSet_, g, g);

        // 2. N-point FFT, horizontal then vertical (in place; the log2(N) butterfly passes run inside the kernel,
        //    one workgroup per row/column).
        run(*horizontalFFTPipeline_, *horizontalFFTSet_, 1, N);
        run(*verticalFFTPipeline_, *verticalFFTSet_, 1, N);

        // 3. Assemble displacement / slope / foam (permutation + Tessendorf choppiness + foam accumulation).
        //    The graph transitions the two maps for OceanDrawPass afterwards.
        run(*assemblePipeline_, *assembleSet_, g, g);
    }

    void OceanTessellationSFERenderpass::RebuildMesh()
    {
        clipmapMesh_ = std::make_unique<OceanClipmapMesh>(
                /*ringCount=*/5,
                /*baseExtent=*/200.0f,
                /*patchCount=*/params_.patchCount);
    }

    void OceanTessellationSFERenderpass::SetParams(const OceanTessellationParams &params)
    {
        const bool meshChanged = params.patchCount != params_.patchCount;

        params_ = params;
        SyncParamsToFrameData();

        if (meshChanged)
            RebuildMesh();
    }

    void OceanTessellationSFERenderpass::SyncParamsToFrameData()
    {
        // Wave
        frameData_.waveAmplitude  = params_.waveAmplitude;
        frameData_.waveFrequency  = params_.waveFrequency;
        frameData_.waveSpeed      = params_.waveSpeed;
        frameData_.waveSteepness  = params_.waveSteepness;
        frameData_.waveAmplitude2 = params_.waveAmplitude2;
        frameData_.waveFrequency2 = params_.waveFrequency2;
        frameData_.waveSpeed2     = params_.waveSpeed2;

        // Tessellation
        frameData_.tessFactor      = params_.tessFactor;
        frameData_.minTessDistance = params_.minTessDistance;
        frameData_.maxTessDistance = params_.maxTessDistance;

        // Wind
        frameData_.windDirection = normalize(params_.windDirection);
        frameData_.timeScale     = params_.timeScale;

        // Visual
        frameData_.oceanColor    = params_.oceanColor;
        frameData_.glossiness    = params_.glossiness;
        frameData_.shallowColor  = params_.shallowColor;
        frameData_.specularPower = params_.specularPower;
        frameData_.foamColor     = params_.foamColor;
        frameData_.foamIntensity = params_.foamIntensity;
        frameData_.foamThreshold = params_.foamThreshold;

        // Planet / sun
        frameData_.planetCenter = params_.planetCenter;
        frameData_.planetRadius = params_.planetRadius;
        frameData_.sunDirection = glm::length(params_.sunDirection) > 1e-6f ? normalize(params_.sunDirection)
                                                                            : Vec3(0.577f, 0.577f, 0.577f);

        // FFT cascade tiling (1 / lengthScale per cascade) and normal strength.
        frameData_.tile0          = 1.0f / fftSettings_.lengthScale0;
        frameData_.tile1          = 1.0f / fftSettings_.lengthScale1;
        frameData_.tile2          = 1.0f / fftSettings_.lengthScale2;
        frameData_.tile3          = 1.0f / fftSettings_.lengthScale3;
        frameData_.normalStrength = fftSettings_.normalStrength.x;
    }

    void OceanTessellationSFERenderpass::UpdateFrameData()
    {
        auto *cam    = CameraController::Get().GetActive();
        auto *window = WindowManager::Get()->GetWindow(0);

        const float dt = std::chrono::duration<float, std::milli>(Engine::Get()->GetDelta()).count();
        accumulatedTime_ += dt;

        const float aspect = window->GetAspectRatio();
        const Mat4 view    = cam->GetView();
        const Mat4 proj    = cam->GetProjection(aspect);

        frameData_.viewProj  = proj * view;
        frameData_.invView   = inverse(view);
        frameData_.invProj   = inverse(proj);
        frameData_.cameraPos = cam->GetPosition();
        frameData_.time      = accumulatedTime_;

        const auto sz         = window->GetSize();
        frameData_.screenSize = Vec2(sz.x, sz.y);

        SyncParamsToFrameData();

        // Recenter the camera-relative ocean clipmap and project it onto the planet sphere. planetCenter is vec3(0)
        // in render coordinates (frameData_.cameraPos is therefore already planet-relative).
        clipmapMesh_->RegenerateAt(frameData_.cameraPos, frameData_.planetCenter, frameData_.planetRadius);
    }

    void OceanTessellationSFERenderpass::UpdateUBO()
    {
        OceanFFTSpectrumUBO spectrumUBO{};
        spectrumUBO.frameTime = accumulatedTime_ * 0.001f; // ms -> s
        spectrumUBO.deltaTime =
                static_cast<float>(std::chrono::duration<double, std::milli>(Engine::Get()->GetDelta()).count());
        spectrumUBO.A              = fftSettings_.damping;
        spectrumUBO.gravity        = fftSettings_.gravity;
        spectrumUBO.repeatTime     = fftSettings_.repeatTime;
        spectrumUBO.damping        = fftSettings_.damping;
        spectrumUBO.depth          = fftSettings_.depth;
        spectrumUBO.lowCutoff      = fftSettings_.lowCutoff;
        spectrumUBO.highCutoff     = fftSettings_.highCutoff;
        spectrumUBO.seed           = fftSettings_.seed;
        spectrumUBO.wind           = fftSettings_.wind;
        spectrumUBO.lambda         = fftSettings_.lambda;
        spectrumUBO.normalStrength = fftSettings_.normalStrength;
        spectrumUBO.N              = fftSettings_.N;
        spectrumUBO.lengthScale0   = static_cast<uint32_t>(fftSettings_.lengthScale0);
        spectrumUBO.lengthScale1   = static_cast<uint32_t>(fftSettings_.lengthScale1);
        spectrumUBO.lengthScale2   = static_cast<uint32_t>(fftSettings_.lengthScale2);
        spectrumUBO.lengthScale3   = static_cast<uint32_t>(fftSettings_.lengthScale3);
        spectrumUBO.foamBias       = fftSettings_.foamBias;
        spectrumUBO.foamDecayRate  = fftSettings_.foamDecayRate;
        spectrumUBO.foamAdd        = fftSettings_.foamAdd;
        spectrumUBO.foamThreshold  = fftSettings_.foamThreshold;

        spectrumUBO_->Update(spectrumUBO);
        ubo_->Update(frameData_);
    }

    // ------------------------------------------------------------------------------------------------------------
    // Draw
    // ------------------------------------------------------------------------------------------------------------

    OceanDrawPass::OceanDrawPass(OceanTessellationSFERenderpass &ocean) : ocean_(ocean) {}

    void OceanDrawPass::Declare(PassBuilder &b)
    {
        const ResourceHandle displacement = b.Read(ocean_.GetDisplacement(), ResourceUsage::SampledTexture);
        const ResourceHandle slope        = b.Read(ocean_.GetSlope(), ResourceUsage::SampledTexture);
        b.WriteColor(b.Get("hdr"), 0);
        b.WriteDepth(b.Get("gbuf_depth"));

        const std::vector<Shader::Define> defines = {
                {"USE_TESSELLATION", "1"},
                {"MAX_TESS_FACTOR", std::to_string(ocean_.GetMaxTessFactor())},
        };

        // Vertex layout is Amaranth::Vertex (0 position, 1 normal, 2 uv, 3 tangent); the clipmap writes position,
        // uv (texCoord) and normal. Each patch is 4 control points (CCW quad), so the pipeline is a PatchList with
        // patchControlPoints = 4.
        pipeline_ = RenderPipelineBuilder()
                            .Shader("Shaders/Ocean/OceanTessellation.shader")
                            .VertexInput(Vertex::GetVertexInput())
                            .Defines(defines)
                            .Topology(RHI::PrimitiveTopology::PatchList)
                            .PatchControlPoints(4)
                            .Depth(RhiRenderPipeline::Depth::ReadWrite)
                            .CullMode(RHI::CullMode::None)
                            .FrontFace(RHI::FrontFace::CounterClockwise)
                            .Create(b.Targets());

        bindings_ = std::make_unique<GraphBindGroup>(*pipeline_, b.Graph());
        bindings_->Entry(ocean_.GetFrameBuffer().GetBindEntry(0))
                .SampledWith(1, displacement, SharedSamplers::GetLinearRepeatSampler())
                .SampledWith(2, slope, SharedSamplers::GetLinearRepeatSampler());
    }

    void OceanDrawPass::Execute(PassContext &ctx)
    {
        RHI::CommandList &cmd = ctx.Cmd();
        pipeline_->Bind(cmd);
        bindings_->Bind(cmd);
        ocean_.GetMesh().Draw(cmd);
    }
} // namespace Amaranth
