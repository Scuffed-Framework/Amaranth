#pragma once

#include <Gui/ImGui/UIRegistry.hpp>
#include <Math/Math.hpp>
#include <Rendering/FrameGraph/FrameGraphPass.hpp>
#include <Rendering/FrameGraph/GraphBindGroup.hpp>
#include <Rendering/RHI/Memory/UniformBuffer.hpp>
#include <Rendering/RHI/Pipelines/ComputePipeline.hpp>
#include <Rendering/RHI/Pipelines/RhiRenderPipeline.hpp>
#include <Rendering/Visuals/Sky/Atmosphere/AtmosphereParams.hpp>

#include "../Atmosphere/LUT/AerialPerspectiveLUT.hpp"
#include "../Atmosphere/LUT/MultiScatterLUT.hpp"
#include "../Atmosphere/LUT/TransmittanceLUT.hpp"
#include "CloudNoise.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace SF::Engine
{
    struct Std140 CloudData
    {
        float cloudBottomRadius;
        float cloudTopRadius;
        float stepCount;
        float lightStepCount;

        float cloudDensityScale;
        float cloudCoverage;

        float time;

        float sdfRangeMetres;
        int frameIndex;

        float cloudDetailScale;
        float cloudBaseNoiseScale;
        float cloudCurlNoiseScale;

        float cloudWeatherUVScale;
        float precipitationBias;
        float FadeDistance2d;
        float fadeSmoothDist;

        Vec2 Wind;
        float Speed;
        float unused;

        // Wrenninge "Oz" multiple-scattering octaves (see CloudCommon.si)
        float msAttenuation;      // a
        float msContribution;     // b
        float msPhaseAttenuation; // c
        float msOctaves;

        // 2D <-> volumetric crossfade (metres above sea level), 2D column sample count
        float transitionStartAltitude;
        float transitionEndAltitude;
        float twoDColumnSamples;
        float reserved0;
    };

    static_assert(sizeof(CloudData) == 112, "CloudData size mismatch - check cpu/gpu side");
    static_assert(sizeof(CloudData) % 16 == 0, "CloudData must satisfy std140 alignment");

    /**
     * @brief Volumetric clouds, compute half: raymarch (quarter res) -> temporal reconstruct (full res) ->
     * composite (full res) in one graph pass. CloudBlitPass then blends the premultiplied composite into "hdr".
     *
     * Graph resources (all names suffixed with the instance name):
     *   reads   "gbuf_depth", "skyview_lut", "aerial_color", "aerial_trans", "aerial_range"
     *           (the atmosphere pass bakes the last four; the graph orders this pass after it)
     *   creates cloud_render, cloud_depth, cloud_fog (quarter res, transient)  and  cloud_composite (full res)
     *   writes  cloud_recon_{color,depth,fog}_{0,1}  persistent ping-pong history, initialised to "no cloud"
     *           ((0,0,0,1): zero light, transmittance 1) whenever (re)allocated, which is what the old per-slot
     *           history ring and its dummy texture used to emulate
     * The static noise textures (CloudNoiseLUTs) are bound directly; the frame graph doesn't track them.
     */
    class CloudSFERenderpass : public RenderPass
    {
    public:
        explicit CloudSFERenderpass(const std::shared_ptr<AtmosphereData> &data, std::string name = "Earth");
        ~CloudSFERenderpass() override { UIRegistry::Get().Unregister(uiHandle); };

        void Declare(PassBuilder &b) override;
        void Execute(PassContext &ctx) override;

        void SetFrameData(const Mat4 &invProj, const Mat4 &invView, const Vec3 &cameraPos, const Vec3 &planetPos,
                          const Vec3 &sunDir, Vec2 screenSize) const;

        void DrawImGuiPanel();

        [[nodiscard]] ResourceHandle GetCompositeResource() const { return composite_; }
        [[nodiscard]] bool DrawThisFrame() const { return drawThisFrame_; }
        [[nodiscard]] const std::string &GetName() const { return name_; }

        bool enabled = true;

        float minAlt = 1500.0f; // metres above planet surface
        float maxAlt = 6000.0f;

        int marchSteps      = 32; // primary ray
        int lightMarchSteps = 8;  // secondary (light accum compute)

        float densityScale = 1.0f;
        float coverage     = 0.5;
        float cloudDetailScale =
                .141f; // 1/km (posKm * scale): 500 m detail tile, ~250 m dominant puffs; see DetailNoise.shader
        float cloudBaseNoiseScale = 0.213f;
        float cloudCurlNoiseScale = 1.0f; // curl displacement STRENGTH (0 = off)

        float cloudWeatherUVScale = 0.020f; // 1/km: one weather tile = 50 km
        float precipitationBias   = 1.0f;
        // Real (volumetric) <-> fake (2D) clouds, metres along the view ray: real clouds start fading at FadeDistance2d
        // and are gone FadeDistance2d + fadeSmoothDist from the camera; the 2D layer (same density field, same height)
        // takes over beyond.
        float FadeDistance2d = 15000.0f;
        float fadeSmoothDist = 10000.0f;
        float time{};
        float sdfRangeMetres{};
        Vec2 Wind    = Vec2{0, 0};
        float Speed  = 0.0f;
        float unused = 0.0f;

        // Wrenninge multiple scattering. Water droplets are strongly forward scattering (g ~ 0.85), so the transport
        // extinction that governs how far diffuse light travels is (1 - g) * sigma ~ 0.15 sigma: light penetrates
        // several times deeper than the 0.5 default, which is what keeps the SIDES of a cumulus bright instead of
        // falling into shadow a few tens of metres from the sunlit surface.
        float msAttenuation      = 0.5f; // a: extinction falloff per octave
        float msContribution     = 0.7f; // b: energy per octave
        float msPhaseAttenuation = 1.0f; // c: eccentricity falloff per octave
        int msOctaves            = 5;

        // Altitude crossfade between the volumetric march and the 2D (column-integrated) layer: volumetric only below
        // start, 2D only above end. The 2D layer is only drawn with the camera above maxAlt, so keep start >= maxAlt.
        float transitionStartAltitude = 7000.0f;
        float transitionEndAltitude   = 30000.0f;
        int twoDColumnSamples         = 6;

        static bool isWindowOpen;

    private:
        void UpdateCloudData();

        std::string name_;
        std::shared_ptr<AtmosphereData> data_;
        std::unique_ptr<UniformBuffer> atmoUBO_;   // binding=29
        std::unique_ptr<UniformBuffer> CloudData_; // binding=21

        std::unique_ptr<CloudNoiseLUTs> cloudNoise_;

        std::unique_ptr<ComputePipeline> raymarchPipeline_;
        std::unique_ptr<ComputePipeline> reconstructPipeline_;
        std::unique_ptr<ComputePipeline> compositePipeline_;

        std::unique_ptr<GraphBindGroup> raymarchSet_;
        // Reconstruct/composite: one per history parity (cur = parity, history = 1 - parity)
        std::unique_ptr<GraphBindGroup> reconstructSet_[2];
        std::unique_ptr<GraphBindGroup> compositeSet_[2];

        ResourceHandle cloudRender_ = kInvalidResource;
        ResourceHandle composite_   = kInvalidResource;
        ResourceHandle reconColor_[2]{kInvalidResource, kInvalidResource};

        float totalTime_{0.0f};
        uint32_t frameCounter_ = 0;
        uint32_t parity_       = 0;
        bool drawThisFrame_    = false;

        std::size_t uiHandle = 0;
    };

    /**
     * @brief Blends the cloud composite (premultiplied) into "hdr" with a fullscreen triangle. Declared after the
     * atmosphere composite so clouds draw over the sky.
     */
    class CloudBlitPass : public RenderPass
    {
    public:
        explicit CloudBlitPass(CloudSFERenderpass &clouds);
        ~CloudBlitPass() override = default;

        void Declare(PassBuilder &b) override;
        void Execute(PassContext &ctx) override;

    private:
        CloudSFERenderpass &clouds_;
        std::unique_ptr<RhiRenderPipeline> pipeline_;
        std::unique_ptr<GraphBindGroup> bindings_;
    };
} // namespace SF::Engine
