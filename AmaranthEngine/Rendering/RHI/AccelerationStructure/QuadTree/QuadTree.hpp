#pragma once
#include <Math/Math.hpp>

namespace Amaranth
{
    class QuadTree
    {
        struct Quad
        {
            Vec3 v1{0, 0, 0}, v2{1, 0, 0}, v3{1, 0, 1}, v4{0, 0, 1};
        };
    };
} // namespace Amaranth
