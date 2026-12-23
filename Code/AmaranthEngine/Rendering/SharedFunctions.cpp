#include "SharedFunctions.hpp"

#include <Engine/Engine.hpp>
#include <Rendering/Camera/CameraController.hpp>

#include <Platform/Windowing/WindowManager.hpp>
#include <Rendering/RHI/Descriptors/BindGroup.hpp>
#include <Rendering/Visuals/Lighting/LightManager.hpp>

#include <Math/Math.hpp>
#include <Math/Time.hpp>
#include <Scene/SceneManager.hpp>


namespace Amaranth
{
    Vec3 GetMainDirectionalLightDirection()
    {
        if (SceneManager::Get()->IsSceneStarted())
        {
            auto lights = SceneManager::Get()->GetScene()->GetLights();

            if (lights.empty())
                return Vec3(0.0f);

            return normalize(lights[0]->direction);
        } else
        {
            return Vec3(0, 1, 0);
        }
    }

    float GetMainDirectionalLightIntensity()
    {
        auto lights = SceneManager::Get()->GetScene()->GetLights();

        if (lights.empty())
            return 0.0f;

        return lights[0]->intensity;
    }

    // TODO: Get current window
    Vec2 GetScreenSize()
    {
        // Physical pixels, not logical/OS-scaled ones - GetSize() differs from
        // this on HiDPI displays, and anything here feeds GPU resource sizing
        // and per-pixel screen-space math (SSR's images + its screenSize UBO
        // field) that must match the real swapchain/gbuffer resolution.
        return Vec2(WindowManager::Get()->GetWindow(0)->GetFramebufferSize().x,
                    WindowManager::Get()->GetWindow(0)->GetFramebufferSize().y);
    }

    Mat4 GetView() { return CameraController::Get().GetActive()->GetView(); }
    Mat4 GetInvView() { return inverse(CameraController::Get().GetActive()->GetView()); }

    Mat4 GetProjection()
    {
        return CameraController::Get().GetActive()->GetProjection(WindowManager::Get()->GetWindow(0)->GetAspectRatio());
    }

    Mat4 GetInvProjection() { return inverse(GetProjection()); }

    Mat4 GetPrevViewProjection() { return CameraController::Get().GetActive()->GetPrevViewProjection(); }

    float GetFarPlane() { return CameraController::Get().GetActive()->GetFarPlane(); }

    float GetNearPlane() { return CameraController::Get().GetActive()->GetNearPlane(); }

    float GetFOV() { return CameraController::Get().GetActive()->GetFieldOfView(); }

    Vec4 GetCameraDirection()
    {
        return Vec4(CameraController::Get().GetActive()->GetFront(),
                    CameraController::Get().GetActive()->GetFarPlane());
    }

    Vec3 GetCameraPosition() { return CameraController::Get().GetActive()->GetPosition(); }
    Vec4 GetCameraPosition4() { return {CameraController::Get().GetActive()->GetPosition(), 1.0f}; }

    DurationAsNanoseconds GetDeltaTime() { return Engine::Get()->GetDelta(); }

    void BindSharedCameraData(int bind, int count, BindGroup *set, const Pipeline *pipeline)
    {
        if (pipeline && !pipeline->HasBinding(static_cast<uint32_t>(bind)))
            return;

        const RHI::RhiBuffer camera = GetSharedCameraBuffer().GetBuffer();

        std::vector<RHI::BindGroupEntry> entries(static_cast<size_t>(count));
        for (int i = 0; i < count; ++i)
        {
            RHI::BindGroupEntry &e = entries[static_cast<size_t>(i)];
            e.binding              = static_cast<uint32_t>(bind);
            e.arrayElement         = static_cast<uint32_t>(i);
            e.type                 = RHI::DescriptorType::UniformBuffer;
            e.buffer               = camera;
            e.offset               = 0;
            e.range                = ~0ull;
        }
        set->Update(entries);
    }
} // namespace Amaranth
