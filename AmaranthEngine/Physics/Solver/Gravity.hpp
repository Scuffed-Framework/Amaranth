#pragma once
#include <stdexcept>


#include "Constants.hpp"

namespace Amaranth::Physics
{
    constexpr double GravitationalForce(const double &m1, const double &m2, const double &r)
    {
        if (r <= 0.0)
            throw std::invalid_argument("Distance must be greater than zero.");

        return (GravitationalConstant * m1 * m2) / (r * r);
    }

    constexpr double GravitationalAcceleration(const double &mass, const double &r)
    {
        if (r <= 0.0 || mass <= 0.0)
            throw std::invalid_argument("Distance and mass must be greater than zero.");

        return (GravitationalConstant * mass) / (r * r);
    }
} // namespace Amaranth::Physics
