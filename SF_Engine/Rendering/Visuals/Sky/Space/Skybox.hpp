#pragma once
#include <Rendering/RHI/Descriptors/BindGroup.hpp>
#include <Rendering/RHI/Images/Image.hpp>
#include <Rendering/RHI/Memory/UniformBuffer.hpp>
#include <Rendering/RHI/Pipelines/RhiRenderPipeline.hpp>
#include <Rendering/Visuals/Sky/TimeManager.hpp>
#include <SplashScreen/SplashScreenRenderer.hpp>

#include <memory>

namespace SF::Engine
{
    class SkyboxSFERenderpass : public RenderPass
    {
        // TODO: Autoregister
    public:
        explicit SkyboxSFERenderpass();

        void Declare(PassBuilder &b) override;
        void Execute(PassContext &ctx) override;

        void SetFrameData(const Mat4 &invProj, const Mat4 &invView, const Vec3 &cameraPos, const Vec3 &planetPos,
                          const Vec3 &sunDir, Vec2 screenSize) const;


    private:
        std::unique_ptr<Cubemap> cubemap_;

        std::unique_ptr<RhiRenderPipeline> pipeline_;
        std::unique_ptr<BindGroup> descSet_;
        std::unique_ptr<UniformBuffer> ubo_;
    };
} // namespace SF::Engine
