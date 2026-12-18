#pragma once

#include <memory>
#include <vector>

#include <Rendering/FrameGraph/FrameGraphPass.hpp>
#include <Rendering/FrameGraph/GraphBindGroup.hpp>
#include <Rendering/RHI/Memory/Buffer.hpp>
#include <Rendering/RHI/Memory/UniformBuffer.hpp>
#include <Rendering/RHI/Pipelines/ComputePipeline.hpp>
#include <Rendering/RHI/Pipelines/RhiRenderPipeline.hpp>

#include "OceanClipmapMesh.hpp"
#include "OceanFFTSpectrum.hpp"
#include "OceanTessellatedMesh.hpp"

namespace SF::Engine
{
    // TODO: end this thing's misery (look at acerola code or something)
    struct OceanTessellationParams
    {
        //  Gerstner waves
        float waveAmplitude = 1.2f;
        float waveFrequency = 0.25f; // wavenumber k (cycles / world unit)
        float waveSpeed     = 1.2f;  // phase speed
        float waveSteepness = 0.7f;  // Q in [0, 1]; controls crest sharpness

        float waveAmplitude2 = 0.5f;
        float waveFrequency2 = 0.6f;
        float waveSpeed2     = 1.8f;

        //  Visual
        Vec3 oceanColor     = Vec3(0.02f, 0.05f, 0.12f);
        float glossiness    = 0.85f;
        Vec3 shallowColor   = Vec3(0.10f, 0.35f, 0.40f);
        float specularPower = 96.0f;
        Vec3 foamColor      = Vec3(0.85f, 0.92f, 0.95f);
        float foamIntensity = 0.60f;
        float foamThreshold = 0.15f;

        //  Tessellation
        float tessFactor      = 64.0f;   // max tess level (capped by device limit)
        float minTessDistance = 20.0f;   // full tess within this distance
        float maxTessDistance = 6000.0f; // tess → 1 at this distance

        //  Animation
        float timeScale    = 1.0f;
        Vec3 windDirection = Vec3(1.0f, 0.0f, 0.3f);

        //  Planet / sun (planetCenter is the planet's center in world/render
        //  coordinates. With the convention "camera starts at sea level at
        //  the origin", planetCenter = (0, -planetRadius, 0) by default.)
        Vec3 planetCenter  = Vec3(0.0f, -6'371'000.0f, 0.0f);
        float planetRadius = 6'371'000.0f;                 // match AtmosphereParams::bottomRadius by default
        Vec3 sunDirection  = Vec3(0.577f, 0.577f, 0.577f); // toward sun, unit vector

        //  Mesh
        // patchCount: coarse grid divisions per axis; total patches = patchCount².
        // 32 → 1024 quad patches; each subdivided by the tessellator at runtime.
        uint32_t patchCount = 32;
        Vec2 patchExtent    = Vec2(16000.0f, 16000.0f);
    };

    //  GPU uniform buffer  –  must match OceanCommon.si layout exactly (std140)
    struct OceanTessellationFrameUBO // offset  size
    {
        // View
        Mat4 viewProj;   //   0      64
        Mat4 invView;    //  64      64
        Mat4 invProj;    // 128      64
        Vec3 cameraPos;  // 192      12
        float time;      // 204       4
        Vec2 screenSize; // 208       8
        float _pad0;     // 216       4
        float _pad1;     // 220       4
        //  224, 16-byte aligned
        // Wave params  (8 floats = 32 bytes)
        float waveAmplitude;  // 224
        float waveFrequency;  // 228
        float waveSpeed;      // 232
        float waveSteepness;  // 236
        float waveAmplitude2; // 240
        float waveFrequency2; // 244
        float waveSpeed2;     // 248
        float tessFactor;     // 252
        // Tessellation / FFT tiling (4 floats = 16 bytes)
        float minTessDistance; // 256
        float maxTessDistance; // 260
        float tile0;           // 264  (was _pad2) -- 1/lengthScale0
        float tile1;           // 268  (was _pad3) -- 1/lengthScale1
        //  272, 16-byte aligned
        Vec3 windDirection; // 272      12
        float timeScale;    // 284       4
        //  288, 16-byte aligned
        // Visual  (each vec3+float = 16 bytes)
        Vec3 oceanColor;      // 288      12
        float glossiness;     // 300       4
        Vec3 shallowColor;    // 304      12
        float specularPower;  // 316       4
        Vec3 foamColor;       // 320      12
        float foamIntensity;  // 332       4
        float foamThreshold;  // 336       4
        float tile2;          // 340  (was _pad4) -- 1/lengthScale2
        float tile3;          // 344  (was _pad5) -- 1/lengthScale3
        float normalStrength; // 348  (was _pad6)
        //  352, 16-byte aligned
        // Planet / sun (vec3+float = 16 bytes, vec3+float = 16 bytes)
        Vec3 planetCenter;  // 352      12  (always vec3(0) in render coords)
        float planetRadius; // 364       4
        Vec3 sunDirection;  // 368      12
        float _pad7;        // 380       4
        //  Total: 384 bytes  (384 / 16 = 24, correctly aligned)
    };
    static_assert(sizeof(OceanTessellationFrameUBO) == 384,
                  "OceanTessellationFrameUBO size mismatch. Check std140 padding");

    /**
     * @brief FFT ocean, simulation half (compute). Draws nothing itself: OceanDrawPass renders the clipmap.
     *
     * Per frame: update the time-evolved spectrum -> horizontal FFT -> vertical FFT -> assemble displacement /
     * slope / foam maps. The initial spectrum (CS_InitializeSpectrum + CS_PackSpectrumConjugate) runs once, on the
     * first frame.
     *
     * Graph images (fixed N x N, layered, RGBA32F; N = OceanFFTSettings::N):
     *   ocean_initial_spectrum  4 layers  persistent  (written once)
     *   ocean_fourier           8 layers  transient   (FFT working set; bound at bindings 3 and 6, see below)
     *   ocean_displacement      4 layers  persistent  (foam lives in alpha and feeds back next frame; zeroed at alloc)
     *   ocean_slope             4 layers  persistent  (zeroed at alloc)
     * It writes persistent images, so it is a cull root.
     *
     * One .shader file holds all six kernels; each pipeline selects its kernel through the OCEAN_FFT_KERNEL define, so
     * a kernel only declares the bindings it uses. Every group is therefore written with the full superset below and
     * GraphBindGroup drops what a kernel doesn't declare:
     *   0 spectrum UBO   1 SpectrumParameters SSBO   2 initial spectrum   3 fourier   4 displacement   5 slope
     *   6 fourier
     * (Bindings 3 and 6 are the same image: the update kernel writes the spectrum there, the FFT kernels transform
     * it in place, assemble reads the result.)
     *
     * Mip chains: the displacement/slope maps have a single mip. The Vulkan-era pass allocated a chain but never
     * generated it, so distance sampling read uninitialised mips; a per-frame blit chain for layered maps is a
     * follow-up.
     */
    class OceanTessellationSFERenderpass : public RenderPass
    {
    public:
        explicit OceanTessellationSFERenderpass(const OceanTessellationParams &params = {});
        ~OceanTessellationSFERenderpass() override = default;

        void Declare(PassBuilder &b) override;
        void Execute(PassContext &ctx) override;

        void SetParams(const OceanTessellationParams &params);
        OceanTessellationParams &GetParams() { return params_; }
        [[nodiscard]] const OceanTessellationParams &GetParams() const { return params_; }

        // Rebuild mesh topology when patchCount changes.
        void RebuildMesh();

        // ---- consumed by OceanDrawPass
        [[nodiscard]] ResourceHandle GetDisplacement() const { return displacement_; }
        [[nodiscard]] ResourceHandle GetSlope() const { return slope_; }
        [[nodiscard]] UniformBuffer &GetFrameBuffer() const { return *ubo_; }
        [[nodiscard]] const OceanClipmapMesh &GetMesh() const { return *clipmapMesh_; }
        [[nodiscard]] int GetMaxTessFactor() const { return static_cast<int>(params_.tessFactor); }

    private:
        void SyncParamsToFrameData(); // copy all params_ → frameData_
        void UpdateFrameData();       // camera / time / clipmap recentre (CPU)
        void UpdateUBO();             // upload frameData_ + spectrum UBO to GPU
        void RunFFT(PassContext &ctx);

        OceanTessellationParams params_;
        OceanTessellationFrameUBO frameData_{};
        OceanFFTSettings fftSettings_{};
        float accumulatedTime_ = 0.0f;
        bool needsInit_        = true; // initial spectrum not generated yet

        std::unique_ptr<UniformBuffer> ubo_;
        std::unique_ptr<UniformBuffer> spectrumUBO_;
        std::unique_ptr<Buffer> spectrumParamsBuf_; // 8 x SpectrumParameters, std430

        // One pipeline per kernel (same shader file, kernel chosen by define) and one group set per pipeline.
        std::unique_ptr<ComputePipeline> initSpectrumPipeline_;   // CS_InitializeSpectrum
        std::unique_ptr<ComputePipeline> packConjugatePipeline_;  // CS_PackSpectrumConjugate
        std::unique_ptr<ComputePipeline> updateSpectrumPipeline_; // CS_UpdateSpectrumForFFT
        std::unique_ptr<ComputePipeline> horizontalFFTPipeline_;  // CS_HorizontalFFT
        std::unique_ptr<ComputePipeline> verticalFFTPipeline_;    // CS_VerticalFFT
        std::unique_ptr<ComputePipeline> assemblePipeline_;       // CS_AssembleMaps

        std::unique_ptr<GraphBindGroup> initSpectrumSet_;
        std::unique_ptr<GraphBindGroup> packConjugateSet_;
        std::unique_ptr<GraphBindGroup> updateSpectrumSet_;
        std::unique_ptr<GraphBindGroup> horizontalFFTSet_;
        std::unique_ptr<GraphBindGroup> verticalFFTSet_;
        std::unique_ptr<GraphBindGroup> assembleSet_;

        ResourceHandle displacement_ = kInvalidResource;
        ResourceHandle slope_        = kInvalidResource;

        std::unique_ptr<OceanClipmapMesh> clipmapMesh_;
    };

    /**
     * @brief Draws the ocean clipmap (tessellated patches, Gerstner + FFT displacement) onto "hdr", depth-tested and
     * depth-written against "gbuf_depth" so later passes (aerial perspective, Hi-Z, SSR) see the water surface.
     *
     * Declare it after the deferred lighting pass (it draws over lit geometry) and before anything that should see
     * the water in depth (atmosphere, HiZ).
     *
     * Descriptor layout (set 0): bind 0 frame UBO, bind 1 displacement maps, bind 2 slope maps (both combined image
     * samplers over the layered images, linear/repeat).
     */
    class OceanDrawPass : public RenderPass
    {
    public:
        explicit OceanDrawPass(OceanTessellationSFERenderpass &ocean);
        ~OceanDrawPass() override = default;

        void Declare(PassBuilder &b) override;
        void Execute(PassContext &ctx) override;

    private:
        OceanTessellationSFERenderpass &ocean_;
        std::unique_ptr<RhiRenderPipeline> pipeline_;
        std::unique_ptr<GraphBindGroup> bindings_;
    };

} // namespace SF::Engine
