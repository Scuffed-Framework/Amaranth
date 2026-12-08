#pragma once
#include <box3d/box3d.h>

namespace SF::Engine::Physics
{
    class RigidBody
    {
        RigidBody() { world.gravity = {0, 9.8, 0}; }
        b3WorldDef world{};
    };
} // namespace SF::Engine::Physics
