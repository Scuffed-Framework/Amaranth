#pragma once
#include <Math/Math.hpp>
#include <Math/Time.hpp>
#include <string>

#include <Rendering/RHI/Pipelines/Pipeline.hpp>

namespace SF::Engine
{
    class ImageDepth;
    class Image2d;
    struct CameraUBO;
    class BindGroup;

    Vec3 GetMainDirectionalLightDirection();
    float GetMainDirectionalLightIntensity();
    Vec2 GetScreenSize();
    Mat4 GetView();
    Mat4 GetInvView();
    Mat4 GetProjection();
    Mat4 GetInvProjection();
    Mat4 GetPrevViewProjection();
    float GetFarPlane();
    float GetNearPlane();
    float GetFOV();
    Vec4 GetCameraDirection();
    Vec3 GetCameraPosition();
    Vec4 GetCameraPosition4();
    DurationAsNanoseconds GetDeltaTime();
    double GetDeltaTimeMilliS();
    int64_t GetDeltaTimeMicroS();
    int64_t GetDeltaTimeNanoS();

    /// Writes the shared camera UBO into `count` consecutive array elements of `bind` in `set`. Skipped if
    /// `pipeline` is given and doesn't declare the binding.
    void BindSharedCameraData(int bind, int count, BindGroup *set, const Pipeline *pipeline = nullptr);
} // namespace SF::Engine
