#pragma once
#include <EntityComponentSystem/Entity.hpp>
#include <Rendering/Camera/Camera.hpp>

namespace Amaranth
{
    // entity
    class PlayerCamera : public Camera
    {
    private:
        bool UseInfiniteFarPlane{};

    public:
    };
} // namespace Amaranth
