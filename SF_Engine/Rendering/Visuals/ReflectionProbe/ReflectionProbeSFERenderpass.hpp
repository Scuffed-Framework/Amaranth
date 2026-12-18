#pragma once

#include <memory>
#include <vector>

#include <Math/Math.hpp>
#include <Rendering/FrameGraph/FrameGraphPass.hpp>
#include <Rendering/FrameGraph/GraphBindGroup.hpp>
#include <Rendering/RHI/Memory/UniformBuffer.hpp>
#include <Rendering/RHI/Pipelines/ComputePipeline.hpp>
#include <Rendering/Visuals/Sky/Atmosphere/AtmosphereSFERenderpass.hpp>

namespace SF::Engine
{
    /**
     * @brief Global reflection probe: one prefiltered RGBA16F cubemap holding the environment, used by
     * SSR (Trace.shader) wherever the screen-space trace has nothing to say -- ray misses, rays that
     * leave the screen, and surfaces rough enough that tracing is skipped entirely.
     *
     * Contents today: the sky, captured from the atmosphere's SkyView LUT (or the analytic
     * sky/ground gradient when no atmosphere exists). Capturing actual scene geometry into the cube
     * is the planned next step; the cube, prefilter chain and the sampling side are already
     * written for it (mip 0 = raw radiance, mips 1..5 = GGX-prefiltered, see ReflectionProbe.si).
     *
     * Pure compute. Graph resources:
     *   reads  "skyview_lut"        (imported by SceneRenderer; the atmosphere pass bakes it, so the graph orders this
     *                                pass after it)
     *   writes "reflection_probe"   persistent cube, 128x128 faces, 6 mips (graph image, kept across frames so the
     *                                capture can run every N frames)
     * It is a cull root (it writes a persistent image), so it runs whether or not SSR is alive.
     *
     * Inside the pass the whole cube is in the General layout (storage write via 2D-array views, sampled read of
     * mip 0 as a cube); afterward the graph hands it to readers as a sampled cube (Resolve().view is a cube view).
     */
    // TODO: probe clouds and the rest of the scene, denoise reflections
    class ReflectionProbeSFERenderpass : public RenderPass
    {
    public:
        ReflectionProbeSFERenderpass();
        ~ReflectionProbeSFERenderpass() override = default;

        void Declare(PassBuilder &b) override;
        void Execute(PassContext &ctx) override;

        // Atmosphere to capture the sky from, or nullptr to use the analytic gradient. Set every
        // frame by SceneRenderer (the atmosphere is created/destroyed at runtime by its controller).
        void SetAtmosphere(const AtmosphereSFERenderpass *atmosphere) { atmosphere_ = atmosphere; }

        // Analytic sky/ground used when there is no atmosphere (rgb * intensity).
        void SetAnalyticSky(const Vec3 &sky, float intensity, const Vec3 &ground)
        {
            analyticSky_       = sky;
            analyticIntensity_ = intensity;
            analyticGround_    = ground;
        }

        // Recapture every N frames (1 = every frame). The sky changes slowly; the first capture
        // always happens immediately.
        void SetUpdateInterval(uint32_t frames) { updateInterval_ = frames == 0 ? 1 : frames; }

        // Face size and number of used mips. kMipCount - 1 MUST equal kProbeMaxMip in
        // Shaders/ReflectionProbe/ReflectionProbe.si.
        static constexpr uint32_t kFaceSize = 128;
        static constexpr uint32_t kMipCount = 6; // 128, 64, 32, 16, 8, 4

    private:
        std::unique_ptr<ComputePipeline> skyPipeline_;
        std::unique_ptr<ComputePipeline> prefilterPipeline_;
        std::unique_ptr<GraphBindGroup> skySet_;
        std::vector<std::unique_ptr<GraphBindGroup>> prefilterSets_; // index m-1 writes mip m

        std::unique_ptr<UniformBuffer> atmoUbo_;   // AtmoUBO-layout copy for ProbeSky.shader
        std::unique_ptr<UniformBuffer> paramsUbo_; // ProbeParams for ProbeSky.shader

        ResourceHandle cube_ = kInvalidResource;

        const AtmosphereSFERenderpass *atmosphere_ = nullptr;
        Vec3 analyticSky_{0.45f, 0.6f, 0.9f};
        Vec3 analyticGround_{0.2f, 0.18f, 0.15f};
        float analyticIntensity_ = 0.6f;

        uint32_t updateInterval_ = 1;
        uint32_t frameCounter_   = 0;
        bool captured_           = false;
    };
} // namespace SF::Engine
