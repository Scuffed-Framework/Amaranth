#pragma once
#include <array>
#include <cmath>

#include "Constants.hpp"

namespace Amaranth::Physics
{
    // Computes standard air density (kg/m^3) from sea level up to the edge of space (100,000 m)
    constexpr double AirDensity(double geometricAltitude)
    {
        if (geometricAltitude < 0.0)
            geometricAltitude = 0.0;

        // Above 100 km (Kármán line), density is effectively vacuum for aerodynamic purposes
        constexpr double MaxAltitude = 100000.0;
        if (geometricAltitude >= MaxAltitude)
            return 0.0;

        // Convert geometric altitude (z) to geopotential altitude (h) to account for gravity drop-off
        double h = (EarthRadius * geometricAltitude) / (EarthRadius + geometricAltitude);

        struct Layer
        {
            double baseGeopotentialHeight; // m
            double baseTemp;               // K
            double basePressure;           // Pa
            double lapseRate;              // K/m
        };

        // U.S. Standard Atmosphere 1976 layers (0 to ~84.85 km geopotential / 86 km geometric)
        constexpr std::array<Layer, 7> layers = {{
                {0.0, 288.15, 101325.000, -0.0065},   // Troposphere
                {11000.0, 216.65, 22632.100, 0.0000}, // Tropopause (isothermal)
                {20000.0, 216.65, 5474.890, 0.0010},  // Stratosphere 1
                {32000.0, 228.65, 868.019, 0.0028},   // Stratosphere 2
                {47000.0, 270.65, 110.906, 0.0000},   // Stratopause (isothermal)
                {51000.0, 270.65, 66.9389, -0.0028},  // Mesosphere 1
                {71000.0, 214.65, 3.95642, -0.0020}   // Mesosphere 2 (up to 84,852 m)
        }};

        constexpr double MaxGeopotential = 84852.0; // ~86,000 m geometric
        double calcHeight                = (h > MaxGeopotential) ? MaxGeopotential : h;

        // Find the active atmospheric layer
        size_t i = 0;
        while (i + 1 < layers.size() && calcHeight >= layers[i + 1].baseGeopotentialHeight)
        {
            ++i;
        }

        const auto &layer  = layers[i];
        double dh          = calcHeight - layer.baseGeopotentialHeight;
        double temperature = layer.baseTemp + layer.lapseRate * dh;
        double pressure;

        if (layer.lapseRate == 0.0)
        {
            // Isothermal layer formula
            pressure = layer.basePressure * std::exp((-StandardGravity * dh) / (AirConstant * layer.baseTemp));
        } else
        {
            // Gradient layer formula
            double exponent = -StandardGravity / (layer.lapseRate * AirConstant);
            pressure        = layer.basePressure * std::pow(temperature / layer.baseTemp, exponent);
        }

        double density = pressure / (AirConstant * temperature);

        // Smoothly taper from 86 km to 0 at 100 km (thermosphere transition)
        if (geometricAltitude > 86000.0)
        {
            double factor = (MaxAltitude - geometricAltitude) / (MaxAltitude - 86000.0);
            density *= factor;
        }

        return density;
    }

    enum class IdealGasVariable
    {
        Pressure,    // Pa
        Volume,      // m^3
        Temperature, // K
        Moles        // mol
    };

    // PV=nRT
    [[nodiscard]] constexpr double ComputePressure(const double volume_m3, const double temperature_K,
                                                   const double moles) noexcept
    {
        return (volume_m3 > 0.0) ? (moles * UniversalGasConstant * temperature_K) / volume_m3
                                 : std::numeric_limits<double>::quiet_NaN();
    }

    // V = (n * R * T) / P  [m^3]
    [[nodiscard]] constexpr double ComputeVolume(const double pressure_Pa, const double temperature_K,
                                                 const double moles) noexcept
    {
        return (pressure_Pa > 0.0) ? (moles * UniversalGasConstant * temperature_K) / pressure_Pa
                                   : std::numeric_limits<double>::quiet_NaN();
    }

    // T = (P * V) / (n * R)  [K]
    [[nodiscard]] constexpr double ComputeTemperature(const double pressure_Pa, const double volume_m3,
                                                      const double moles) noexcept
    {
        return (moles > 0.0) ? (pressure_Pa * volume_m3) / (moles * UniversalGasConstant)
                             : std::numeric_limits<double>::quiet_NaN();
    }

    // n = (P * V) / (R * T)  [mol]
    [[nodiscard]] constexpr double ComputeMoles(const double pressure_Pa, const double volume_m3,
                                                const double temperature_K) noexcept
    {
        return (temperature_K > 0.0) ? (pressure_Pa * volume_m3) / (UniversalGasConstant * temperature_K)
                                     : std::numeric_limits<double>::quiet_NaN();
    }

} // namespace Amaranth::Physics
