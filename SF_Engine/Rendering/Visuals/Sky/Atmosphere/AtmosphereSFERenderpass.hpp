#pragma once

#include <memory>
#include <string>

#include <Math/Math.hpp>
#include <Rendering/FrameGraph/FrameGraphPass.hpp>
#include <Rendering/FrameGraph/GraphBindGroup.hpp>
#include <Rendering/RHI/Images/Image.hpp>
#include <Rendering/RHI/Memory/UniformBuffer.hpp>
#include <Rendering/RHI/Pipelines/ComputePipeline.hpp>
#include <Rendering/RHI/Pipelines/RhiRenderPipeline.hpp>

#include "LUT/AtmoLUTs.hpp"
#include "LUT/MultiScatterLUT.hpp"
#include "LUT/SkyViewLUT.hpp"
#include "LUT/TransmittanceLUT.hpp"

namespace SF::Engine
{
    /**
     * @brief Atmosphere compute half. Re-bakes the sky-view and aerial-perspective LUTs, then runs atmo_cs into its
     * own private image "atmo_color_<name>" (it never touches "hdr" directly). AtmosphereCompositePass then blends
     * that into "hdr" with a fullscreen triangle.
     *
     * Graph resources:
     *   reads   "gbuf_depth"
     *   writes  "skyview_lut", "aerial_color", "aerial_trans", "aerial_range"  (imported by SceneRenderer: the LUT
     *           images are process-wide, so with several atmospheres the last one in declaration order wins)
     *   creates "atmo_color_<name>" (RGBA16F, view-sized, transient)
     *
     * It writes imported images, so it is a cull root and always runs. The graph orders ReflectionProbe (which reads
     * "skyview_lut") and the cloud passes (which read the aerial LUTs) after it.
     */
    class AtmosphereSFERenderpass : public RenderPass
    {
    public:
        explicit AtmosphereSFERenderpass(std::string name = "Earth", const AtmosphereParams &params = {});
        ~AtmosphereSFERenderpass() override = default;

        void Declare(PassBuilder &b) override;
        void Execute(PassContext &ctx) override;

        void SetFrameData(const Mat4 &invProj, const Mat4 &invView, const Vec3 &cameraPos, const Vec3 &planetPos,
                          const Vec3 &sunDir, Vec2 screenSize);

        void SetParams(const AtmosphereParams &params) { params_ = params; }

        AtmosphereParams &GetParams() { return params_; }
        [[nodiscard]] const AtmosphereParams &GetParams() const { return params_; }

        // This frame's atmosphere UBO contents (camera/sun in atmosphere space). Read by
        // ReflectionProbeSFERenderpass so the probe samples the sky with the exact same view/sun data.
        [[nodiscard]] const AtmosphereFrameUBO &GetFrameData() const { return frameData_; }

        [[nodiscard]] const std::string &GetName() const { return name_; }
        [[nodiscard]] ResourceHandle GetColorResource() const { return atmoColor_; }

    private:
        std::string name_;
        AtmosphereParams params_;

        std::unique_ptr<ComputePipeline> pipeline_;
        std::unique_ptr<GraphBindGroup> bindings_;
        std::unique_ptr<UniformBuffer> ubo_;

        ResourceHandle atmoColor_ = kInvalidResource;

        AtmosphereFrameUBO frameData_{};
    };

    /**
     * @brief Blends "atmo_color_<name>" into "hdr" as a fullscreen-triangle draw. Must be declared after the
     * deferred lighting pass (it blends onto lit geometry, so DeferredLight's output must already be in "hdr"): the
     * graph keeps declaration order among independent passes and orders reads/writes of "hdr" by it.
     */
    class AtmosphereCompositePass : public RenderPass
    {
    public:
        explicit AtmosphereCompositePass(AtmosphereSFERenderpass &atmosphere);
        ~AtmosphereCompositePass() override = default;

        void Declare(PassBuilder &b) override;
        void Execute(PassContext &ctx) override;

    private:
        AtmosphereSFERenderpass &atmosphere_;
        std::unique_ptr<RhiRenderPipeline> pipeline_;
        std::unique_ptr<GraphBindGroup> bindings_;
    };
} // namespace SF::Engine
