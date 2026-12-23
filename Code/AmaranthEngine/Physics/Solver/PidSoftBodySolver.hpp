#pragma once
// All calculations are done in the metric system
#include <Globals.hpp>
#include <Math/Math.hpp>
#include <Math/Transform.hpp>
#include "Gas.hpp"

namespace Amaranth::Physics
{
    struct SoftBodyWorldInfo
    {
        float airDensity;
    };

    struct SoftBody
    {
        Transform transform;
        SoftBodyWorldInfo worldInfo;

        SoftBody(Transform t) : transform(t)
        {
            worldInfo            = {};
            worldInfo.airDensity = AirDensity(transform.position.y);
        }
    };

    class PIDSoftBodySolver
    {
    };
} // namespace Amaranth::Physics
