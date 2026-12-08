#pragma once
#include <cstddef>
#include <numbers>

namespace SF::Engine::Physics
{
    inline constexpr float AirConstant            = 287.05f;
    inline constexpr double GravitationalConstant = 6.67430e-11; // Gravitational constant (N·m²/kg²)
    inline constexpr double EarthRadius           = 6356766.0;   // Earth radius for geopotential altitude (m)
    inline constexpr double StandardGravity       = 9.80665;     // Standard gravity at sea level (m/s²)
    inline constexpr int WaterDensity             = 1;           // 1.025 for salt water, negligible
    inline constexpr double UniversalGasConstant  = 8.314462618;
} // namespace SF::Engine::Physics
